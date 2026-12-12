// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
// Stream layouts from the A2FileCmd XL 1.0 readers and oracle fixtures.
#include "ExtendedPreview.h"
#include "ChatMauvePalette.h"
#include "hgrpaint/HgrPaintModel.h"
#include <algorithm>
#include <cstring>

namespace pom2
{
namespace
{
using Bytes = std::vector<uint8_t>;
bool rle(const Bytes& bytes, Bytes& page, size_t limit)
{
    if (bytes.size() < 8 || bytes[4] != 1 || bytes[5] || bytes[6] || bytes[7] != limit / 256)
        return false;
    for (size_t at = 8; at < bytes.size();) {
        unsigned cmd = bytes[at++], count = (cmd & 128) ? (cmd & 127) + 3 : cmd + 1;
        unsigned input = cmd & 128 ? 1 : count;
        if (input > bytes.size() - at || count > limit - page.size())
            return false;
        for (unsigned i = 0; i < count; ++i)
            page.push_back(bytes[at + i % input]);
        at += input;
    }
    return page.size() == limit;
}
bool lz4fh(const Bytes& b, Bytes& page)
{
    if (b.empty() || b[0] != 0x66)
        return false;
    for (size_t at = 1; at < b.size();) {
        unsigned token = b[at++], literals = token >> 4, match = token & 15;
        if (literals == 15) {
            if (at == b.size())
                return false;
            literals += b[at++];
        }
        if (literals > b.size() - at || literals > 8192 - page.size())
            return false;
        page.insert(page.end(), b.begin() + at, b.begin() + at + literals);
        at += literals;
        if (match == 15) {
            if (at == b.size())
                return false;
            unsigned extra = b[at++];
            if (extra == 254) {
                page.resize(8192);
                return at == b.size();
            }
            if (extra == 253)
                continue;
            match += extra;
        }
        match += 4;
        if (b.size() - at < 2 || match > 8192 - page.size())
            return false;
        size_t source = b[at] | (unsigned(b[at + 1]) << 8);
        at += 2;
        if (source >= page.size())
            return false;
        for (unsigned i = 0; i < match; ++i) {
            auto v = page[source + i];
            page.push_back(v);
        }
    }
    return false;
}
bool paint816(const Bytes& b, bool two, Bytes& page)
{
    size_t at = two ? 8 : 0;
    page.resize(two ? 16384 : 8192);
    for (unsigned bank = 0; bank < (two ? 2u : 1u); ++bank) {
        if (at >= b.size() || b[at++] != 255)
            return false;
        for (unsigned pos = 0; pos < 7680;) {
            if (at >= b.size())
                return false;
            unsigned tag = b[at++], count = tag & 128 ? (tag >> 2) & 31 : tag;
            if (!count) {
                if (at == b.size())
                    return false;
                count = b[at++];
            }
            unsigned input = tag & 128 ? 1u << (tag & 3) : count;
            if (!count || count > 7680 - pos || input > b.size() - at)
                return false;
            for (unsigned i = 0; i < count; ++i, ++pos)
                page[bank * 8192 + hgrpaint::hgrByteOffset(0, pos % 192) + 39 - pos / 192] =
                    b[at + i % input];
            at += input;
        }
    }
    return true;
}
enum class RgbScreen { Color, Mono, Mixed };
void rgbScreen(const Bytes& page, RgbScreen mode, DiskFilePreview& out)
{
    out.width = 560;
    out.height = 192;
    out.aspect = 280.f / 192;
    out.rgba.resize(560 * 192);
    for (unsigned y = 0; y < 192; ++y) {
        size_t row = hgrpaint::hgrByteOffset(0, y);
        uint8_t bytes[80], dot[560];
        for (unsigned b = 0; b < 80; ++b) {
            bytes[b] = page[(b % 2) * 8192 + row + b / 2];
            for (unsigned k = 0; k < 7; ++k)
                dot[b * 7 + k] = (bytes[b] >> k) & 1;
        }
        bool lastColor = true;
        uint8_t lastBit = 0;
        for (unsigned b = 0; b < 80; ++b) {
            bool color = mode == RgbScreen::Color || (mode == RgbScreen::Mixed && (bytes[b] & 128));
            unsigned nextCell = (b * 7 + 3) & ~3u;
            for (unsigned x = b * 7; x < (b + 1) * 7; ++x) {
                unsigned c = 0;
                if (!color) {
                    lastBit = dot[x];
                    c = lastBit ? 15 : 0;
                } else if (!lastColor && x < nextCell)
                    c = lastBit ? 15 : 0;
                else {
                    unsigned k = x & ~3u;
                    c = dot[k] | (dot[k + 1] << 1) | (dot[k + 2] << 2) | (dot[k + 3] << 3);
                    c = ((c << 1) | (c >> 3)) & 15;
                }
                out.rgba[y * 560 + x] = video::kChatMauveLoResPalette[c];
            }
            lastColor = color;
        }
    }
}
bool extasie(const Bytes& b, Bytes& page)
{
    if (b.size() < 3 || b.size() > 65535 || (b[0] + unsigned(b[1]) * 256) != b.size())
        return false;
    page.resize(16384);
    unsigned pos = 0;
    for (size_t at = 2; at < b.size();) {
        unsigned cmd = b[at++], count = cmd & 127;
        if (!count)
            count = 128;
        unsigned input = cmd & 128 ? 1 : count;
        if (input > b.size() - at || count > 15360 - pos)
            return false;
        for (unsigned i = 0; i < count; ++i, ++pos)
            page[pos / 7680 * 8192 + hgrpaint::hgrByteOffset(0, pos % 192) + (pos / 192) % 40] =
                b[at + i % input];
        at += input;
    }
    return pos == 15360;
}
bool arlequin(const Bytes& b, Bytes& page)
{
    unsigned w = b[0], h = b[1];
    if (!w || w > 20 || !h || h > 192)
        return false;
    uint8_t count = 1, mask = 255, last = 0;
    size_t at = 4;
    page.resize(16384);
    for (unsigned y = 0; y < h; ++y)
        for (unsigned x = 0; x < w * 4; ++x) {
            bool rotate = --count != 0;
            if (!rotate) {
                count = 1;
                while (at < b.size() && !b[at]) {
                    ++at;
                    mask ^= 128;
                }
                if (at == b.size())
                    return false;
                uint8_t cmd = b[at++];
                if (cmd >= 128)
                    last = cmd;
                else {
                    last = (last & 127) | ((cmd & 64) << 1);
                    count = cmd & 63;
                    rotate = true;
                }
            }
            if (rotate)
                last = uint8_t((last << 1) | (last >> 7));
            unsigned pos =
                (x % 2) * 8192 + hgrpaint::hgrByteOffset(0, (192 - h) / 2 + y) + ((20 - w) / 2) * 2 + x / 2;
            page[pos] = (last | 128) & mask;
        }
    return true;
}
bool lowScreen(const Bytes& b, bool header, DiskFilePreview& out)
{
    unsigned width = header && b.size() >= 8 ? b[4] : b.size() == 2048 ? 80 : 40;
    unsigned height = header && b.size() >= 8 ? b[5] : 48;
    bool wide = width == 80;
    if (header && (b.size() < 8 || b[3] != 1 || (width != 40 && !wide) || !height || height > 48 ||
                   height % 2 || b[6] != wide || b[7] || b.size() != 8 + width * height / 2))
        return false;
    unsigned half = header ? height * 20 : 1024;
    Bytes cells;
    for (unsigned y = 0; y < height / 2; ++y) {
        unsigned row = header ? 8 + y * 40 : (y & 7) * 128 + (y >> 3) * 40;
        for (unsigned x = 0; x < width; ++x)
            cells.push_back(b[row + (wide ? (x % 2) * half + x / 2 : x)]);
    }
    unsigned blanks = 0, solid = 0;
    for (auto v : cells) {
        blanks += v == 32 || v == 160 || v == 224;
        solid += (v >> 4) == (v & 15);
    }
    if (!header && blanks * 4 >= cells.size() && blanks > solid) {
        out.format = wide ? "80-column text screen" : "40-column text screen";
        for (unsigned i = 0; i < cells.size(); ++i) {
            auto c = cells[i];
            if (wide && c >= 64 && c < 96)
                c = '#';
            else if (c < 32 || (c >= 128 && c < 160))
                c = (c & 31) | 64;
            else if (!wide && c >= 96 && c < 128)
                c = (c & 31) | 32;
            c &= 127;
            out.text += c == 127 ? '.' : char(c);
            if ((i + 1) % width == 0)
                out.text += '\n';
        }
    } else {
        out.format = wide ? "Double lo-res" : "Lo-res";
        out.width = width;
        out.height = height;
        out.aspect = 280.f / 192 * 48 / height;
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x) {
                unsigned c = (cells[y / 2 * width + x] >> (4 * (y % 2))) & 15;
                if (wide && !(x % 2))
                    c = ((c << 1) | (c >> 3)) & 15;
                out.rgba.push_back(video::kChatMauveLoResPalette[c]);
            }
    }
    return true;
}
} // namespace
void previewFotoPair(const Bytes& first, const Bytes& second, DiskFilePreview& out)
{
    if (first.size() != 8192 || second.size() != 8192 || first[0x7a] != 'S' || first[0x79] > 9) {
        out.message = "Invalid Purplesoft picture pair.";
        return;
    }
    unsigned mode = first[0x79];
    if (mode < 5)
        out = previewDiskFile(true, 8, 0, second);
    else {
        Bytes page = first;
        page.insert(page.end(), second.begin(), second.end());
        rgbScreen(page, mode == 9 ? RgbScreen::Mono : RgbScreen::Color, out);
    }
    out.format = "Purplesoft GRLOAD (mode " + std::to_string(mode) + ")";
}
bool previewAppleScreen(unsigned type, unsigned aux, const std::string& name, const Bytes& b,
                        DiskFilePreview& out)
{
    Bytes page;
    const char* label = nullptr;
    bool good = false;
    if ((type == 0xf2 && b.size() >= 2) ||
        ((type == 0xf8 || type == 6) && b.size() >= 4 && b[2] == 'g' && b[3] == 's')) {
        bool ext = type == 0xf2;
        out.format = ext ? "Extasie" : "Arlequin";
        if (ext ? extasie(b, page) : arlequin(b, page))
            rgbScreen(page, RgbScreen::Mixed, out);
        else
            out.message = "Invalid or incomplete mixed-mode picture.";
        return true;
    }
    if ((type == 6 || type == 8) && b.size() == 16384 && name.size() > 5 &&
        (name.compare(name.size() - 5, 5, ".A2FM") == 0 || name.compare(name.size() - 5, 5, ".A2FC") == 0)) {
        out.format = name.back() == 'M' ? "Double Hi-Res monochrome" : "Double Hi-Res color";
        rgbScreen(b, name.back() == 'M' ? RgbScreen::Mono : RgbScreen::Color, out);
        return true;
    }
    if (type == 6 && aux == 0x4000 && (name.rfind("PH.", 0) == 0 || name.rfind("BN.", 0) == 0)) {
        out.format = "Newsroom bitmap";
        if (b.size() >= 8 && b[3] >= b[2] && b[5] >= b[4]) {
            unsigned w = (b[5] - b[4]) / 7 + 1, h = b[3] - b[2] + 1, len = w * h;
            if (h <= 192 && len == b[0] + 256u * b[1] && len + 8 <= b.size() &&
                b[b.size() - len - 1] == 255) {
                out.width = w * 7;
                out.height = h;
                for (size_t i = b.size() - len; i < b.size(); ++i)
                    for (unsigned k = 0; k < 7; ++k)
                        out.rgba.push_back(b[i] & (1 << k) ? 0xffffffff : 0xff000000);
                return true;
            }
        }
        out.message = "Invalid Newsroom frame or bitmap.";
        return true;
    }
    if (type == 6 && name.size() > 4 && name.compare(name.size() - 4, 4, ".RAW") == 0 &&
        (b.size() == 8192 || b.size() == 16384)) {
        out = previewDiskFile(true, 8, 0, b);
        return true;
    }
    if (type == 6 && aux == 0x2000 && b.size() == 8194 && name.size() > 5 &&
        name.compare(name.size() - 5, 5, ".PICT") == 0) {
        page.assign(b.begin(), b.begin() + 8192);
        out = previewDiskFile(true, 8, 0, page);
        out.format = "Logo SAVEPICT";
        return true;
    }
    if (b.size() >= 4 && (!std::memcmp(b.data(), "HGRR", 4) || !std::memcmp(b.data(), "DHRR", 4))) {
        label = b[0] == 'H' ? "HGRR" : "DHRR";
        good = rle(b, page, b[0] == 'H' ? 8192 : 16384);
    } else if (type == 8 && aux == 0x8066) {
        label = "LZ4FH";
        good = lz4fh(b, page);
    } else if (type == 6 && (aux == 0xe001 || aux == 0xe002)) {
        label = "816/Paint";
        good = paint816(b, aux == 0xe002, page);
    } else if (type == 6 && aux == 0x1df0 && b.size() == 8720) {
        label = "Movie Maker shape sheet";
        page.assign(b.begin() + 528, b.end());
        good = true;
    } else if (type == 6 &&
               (name.rfind("PICTR.", 0) == 0 ||
                (name.size() > 4 && name.compare(name.size() - 4, 4, ".BKG") == 0)) &&
               (b.size() == 8184 || b.size() == 8192)) {
        label = "Hi-Res";
        page = b;
        good = true;
    } else if (type != 4 && b.size() >= 3 && !std::memcmp(b.data(), "DGR", 3)) {
        if (lowScreen(b, true, out))
            return true;
        label = "DGR";
    } else if (type == 6 && (aux == 0x400 || name.find(".SCREEN") != std::string::npos) &&
               (b.size() == 1024 || b.size() == 2048))
        return lowScreen(b, false, out);
    else
        return false;
    if (good)
        out = previewDiskFile(true, 8, 0, page);
    else
        out.message = "Invalid or incomplete picture.";
    out.format = label;
    return true;
}
} // namespace pom2

// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "ExtendedPreview.h"
#include <algorithm>
#include <cstring>

namespace pom2
{
namespace
{
using Bytes = std::vector<uint8_t>;
unsigned word(const Bytes& b, size_t at)
{
    return b[at] | (unsigned(b[at + 1]) << 8);
}
struct Sheet {
    DiskFilePreview& out;
    unsigned cellW, cellH;
    Sheet(DiskFilePreview& result, unsigned w, unsigned h, unsigned count)
        : out(result), cellW(w + 1), cellH(h + 1)
    {
        out.width = int(cellW * std::min(count, 16u));
        out.height = int(cellH * ((count + 15) / 16));
        out.rgba.assign(size_t(out.width) * out.height, 0xff101010);
    }
    void ink(unsigned index, unsigned x, unsigned y)
    {
        unsigned px = index % 16 * cellW + x, py = index / 16 * cellH + y;
        out.rgba[py * out.width + px] = 0xffffffff;
    }
};
bool printFont(const Bytes& b, bool modern, unsigned aux, DiskFilePreview& out)
{
    unsigned count = modern ? 95 : 59, start = (modern || aux == 0x5ff4) ? 12 : 0;
    unsigned data = start + 4 * count;
    if (b.size() < data || b.size() > 16384 || (modern && word(b, 6) != b.size() - data))
        return false;
    Sheet sheet(out, 48, 64, count);
    for (unsigned i = 1; i < count; ++i) {
        if (i == 32)
            continue;
        unsigned w = b[start + i] & 127, h = b[start + count + i], stride = (w + 7) / 8;
        unsigned at = b[start + 2 * count + i] | (unsigned(b[start + 3 * count + i]) << 8);
        if (modern)
            at += data;
        else {
            if (at < aux + data)
                return false;
            at -= aux;
        }
        if (w > 48 || h > 64 || at > b.size() || stride * h > b.size() - at)
            return false;
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x)
                if (b[at + y * stride + x / 8] & (128 >> (x % 8)))
                    sheet.ink(i, x, y);
    }
    return true;
}
bool fontrix(const Bytes& b, DiskFilePreview& out)
{
    if (b.size() < 384 || b.size() > 20480)
        return false;
    unsigned count = b[16], first = b[17], h = b[20];
    if (!count || count > 94 || first < 33 || first + count > 127 || !h || h > 32 || b[18] > 1)
        return false;
    Sheet sheet(out, 32, h, count);
    for (unsigned i = 0; i < count; ++i) {
        unsigned p = 32 + 2 * (first + i - 32), a = word(b, p), end = word(b, p + 2);
        if (a < 384 || end < a || end > b.size() || (end - a) % h || (end - a) / h > 4)
            return false;
        unsigned stride = (end - a) / h;
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < 8 * stride; ++x)
                if (b[a + y * stride + x / 8] & (1 << (x % 8)))
                    sheet.ink(i, x, y);
    }
    return true;
}
bool mgtk(const Bytes& b, DiskFilePreview& out)
{
    if (b.size() < 4 || (b[0] != 0 && b[0] != 128))
        return false;
    unsigned count = b[1] + 1, h = b[2], planes = b[0] ? 2 : 1;
    if (!h || b.size() != 3 + count * (1 + h * planes))
        return false;
    Sheet sheet(out, 7 * planes, h, count);
    for (unsigned i = 0; i < count; ++i) {
        if (b[3 + i] > 7 * planes)
            return false;
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < b[3 + i]; ++x)
                if (b[3 + count + (y * planes + x / 7) * count + i] & (1 << (x % 7)))
                    sheet.ink(i, x, y);
    }
    return true;
}
bool shapes(const Bytes& b, DiskFilePreview& out)
{
    if (b.size() < 4 || !b[0] || 2 + 2u * b[0] > b.size())
        return false;
    Sheet sheet(out, 40, 40, b[0]);
    size_t budget = 1024 * 1024;
    for (unsigned i = 0; i < b[0]; ++i) {
        size_t at = word(b, 2 + 2 * i);
        if (!at || at == b.size())
            continue; // Unassigned slots in SC.SHIP2.SHAPE.
        if (at < 2 + 2u * b[0] || at > b.size())
            return false;
        std::vector<std::pair<unsigned, unsigned>> dots;
        uint8_t x = 128, y = 128;
        unsigned left = 255, top = 255, right = 0, bottom = 0;
        const auto step = [&](unsigned v) {
            if (v & 4) {
                dots.emplace_back(x, y);
                left = std::min<unsigned>(x, left);
                top = std::min<unsigned>(y, top);
                right = std::max<unsigned>(x, right);
                bottom = std::max<unsigned>(y, bottom);
            }
            switch (v & 3) {
            case 0:
                --y;
                break;
            case 1:
                ++x;
                break;
            case 2:
                ++y;
                break;
            case 3:
                --x;
                break;
            }
        };
        while (at < b.size() && b[at]) {
            if (!budget--)
                return false;
            unsigned v = b[at++];
            step(v & 7);
            if (v >> 3)
                step((v >> 3) & 7);
            if (v >> 6)
                step(v >> 6);
        }
        if (at == b.size())
            return false;
        if (dots.empty())
            continue;
        unsigned dx = (39 - std::min(right - left, 39u)) / 2, dy = (39 - std::min(bottom - top, 39u)) / 2;
        for (auto point : dots) {
            unsigned px = point.first - left + dx, py = point.second - top + dy;
            if (px < 40 && py < 40)
                sheet.ink(i, px, py);
        }
    }
    return true;
}
} // namespace
bool previewGlyphs(unsigned type, unsigned aux, const std::string& name, const Bytes& b, DiskFilePreview& out)
{
    bool good = false;
    if ((type == 6 && (aux == 0x5ff4 || aux == 0x6000) && b.size() >= 236) ||
        (type == 0xf5 && aux == 0x1000)) {
        out.format = "Print Shop font";
        good = printFont(b, type == 0xf5, aux, out);
        if (!good && type == 6) {
            out = {};
            return false;
        }
    } else if (b.size() >= 27 && (!std::memcmp(b.data() + 24, "\x90\xf7\xb2", 3) ||
                                  !std::memcmp(b.data() + 24, "\x6f\x08\x4d", 3))) {
        out.format = "Fontrix";
        good = fontrix(b, out);
    } else if (type == 7 && mgtk(b, out)) {
        out.format = "MGTK font";
        good = true;
    } else if ((type == 7 ||
                (type == 6 && (name.find(".SET") != name.npos || name.find(".FONT") != name.npos))) &&
               (b.size() == 768 || b.size() == 1024)) {
        out.format = b.size() == 768 ? "HGR font (96 glyphs)" : "HGR font (128 glyphs, Apple II / Apple ///)";
        Sheet sheet(out, 7, 8, unsigned(b.size() / 8));
        for (unsigned at = 0; at < b.size(); ++at)
            for (unsigned x = 0; x < 7; ++x)
                if (b[at] & (1 << x))
                    sheet.ink(at / 8, x, at % 8);
        good = true;
    } else if (type == 6 && name.find("SHAPE") != name.npos) {
        out.format = "Applesoft shape table";
        good = shapes(b, out);
        if (!good) {   // only a name: the file may be anything
            out = {};
            return false;
        }
    } else if ((type == 0xf5 && aux == 0x2000 && b.size() == 264) ||
               (type == 6 && (aux & 0xcfff) == 0x4800 && (b.size() == 144 || b.size() == 148))) {
        out.format = "Print Shop border patterns";
        Sheet sheet(out, 24, 14, 3);
        for (unsigned i = 0; i < 3; ++i)
            for (unsigned y = 0; y < 14; ++y)
                for (unsigned x = 0; x < 24; ++x) {
                    bool ink = type == 0xf5 ? (b[12 + i * 42 + y * 3 + x / 8] & (128 >> (x % 8))) != 0
                                            : (b[(b.size() == 148 ? 4 : 0) + i * 48 + x + (y < 7 ? 24 : 0)] &
                                               (1 << (y % 7))) != 0;
                    if (ink)
                        sheet.ink(i, x, y);
                }
        good = true;
    } else {
        out = {};
        return false;
    }
    if (!good) {
        out.rgba.clear();
        out.width = out.height = 0;
        out.message = "Invalid or incomplete glyph table.";
    }
    return true;
}
} // namespace pom2

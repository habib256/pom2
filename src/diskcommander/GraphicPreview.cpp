// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "ExtendedPreview.h"
#include "ZlibStream.h"
#include "VidHDShrRow.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>

#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_ONLY_BMP
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_GIF
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace pom2
{
namespace
{
using Bytes = std::vector<uint8_t>;
unsigned word(const Bytes& b, size_t i)
{
    return b[i] | unsigned(b[i + 1]) << 8;
}
bool sig(const Bytes& b, size_t at, const char* s, size_t n)
{
    return at <= b.size() && n <= b.size() - at && !std::memcmp(b.data() + at, s, n);
}
bool gif(const Bytes& b, DiskFilePreview& out)
{
    if (b.size() < 13)
        return false;
    unsigned w = word(b, 6), h = word(b, 8);
    if (!w || !h || uint64_t(w) * h > 8 * 1024 * 1024)
        return false;
    const auto paletteSize = [](uint8_t flags) -> unsigned { return flags & 128 ? 6u << (flags & 7) : 0u; };
    size_t at = 13 + paletteSize(b[10]), count = 0;
    bool ended = false;
    out.animationPlays = 1;
    int pendingDelay = 0;
    std::vector<int> frameDelays;
    while (at < b.size()) {
        auto tag = b[at++];
        if (tag == 0x3b) {
            ended = true;
            break;
        }
        if (tag == 0x21) {
            if (at == b.size())
                return false;
            const auto label = b[at++];
            if (label == 0xf9 && b.size() - at >= 6 && b[at] == 4)
                pendingDelay = 10 * word(b, at + 2);
            if (label == 0x01) pendingDelay = 0; // Plain Text consumes the graphic control extension.
            if (label == 0xff && b.size() - at >= 17 && b[at] == 11 &&
                (sig(b, at + 1, "NETSCAPE2.0", 11) || sig(b, at + 1, "ANIMEXTS1.0", 11)) &&
                b[at + 12] == 3 && b[at + 13] == 1) {
                unsigned repeat = word(b, at + 14);
                out.animationPlays = repeat ? int(repeat + 1) : 0;
            }
        } else if (tag == 0x2c) {
            if (b.size() - at < 9)
                return false;
            at += 9 + paletteSize(b[at + 8]);
            if (at >= b.size())
                return false;
            ++at;
            frameDelays.push_back(pendingDelay);
            pendingDelay = 0;
            if (++count > 1024 || count * w * uint64_t(h) > 8 * 1024 * 1024)
                return false;
        } else
            return false;
        for (;;) {
            if (at >= b.size())
                return false;
            unsigned n = b[at++];
            if (!n)
                break;
            if (n > b.size() - at)
                return false;
            at += n;
        }
    }
    if (!ended || !count || b.size() > 32 * 1024 * 1024)
        return false;
    int x, y, frames, channels, *delays = nullptr;
    auto* pixels = stbi_load_gif_from_memory(b.data(), int(b.size()), &delays, &x, &y, &frames, &channels, 4);
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> image(pixels, stbi_image_free);
    std::unique_ptr<int, decltype(&stbi_image_free)> timing(delays, stbi_image_free);
    if (!image || !timing || frames != int(count) || x != int(w) || y != int(h))
        return false;
    out.width = x;
    out.height = y;
    if (count == 1) {
        out.rgba.resize(w * h);
        std::memcpy(out.rgba.data(), pixels, out.rgba.size() * 4);
    } else {
        out.animation.resize(w * h * count);
        std::memcpy(out.animation.data(), pixels, out.animation.size() * 4);
        out.frameDelayMs = std::move(frameDelays);
    }
    return true;
}
bool macPaint(const Bytes& b, size_t at, size_t end, DiskFilePreview& out)
{
    if (end - at < 512 || word(b, at) || b[at + 2] || (b[at + 3] != 0 && b[at + 3] != 2))
        return false;
    at += 512;
    out.rgba.reserve(576 * 720);
    for (int y = 0; y < 720; ++y) {
        unsigned written = 0;
        while (written < 72) {
            if (at >= end)
                return false;
            unsigned control = b[at++];
            if (control == 128)
                continue;
            unsigned n = control < 128 ? control + 1 : 257 - control;
            unsigned used = control < 128 ? n : 1;
            if (used > end - at || n > 72 - written)
                return false;
            for (unsigned i = 0; i < n; ++i) {
                unsigned v = b[at + (control < 128 ? i : 0)];
                for (int bit = 7; bit >= 0; --bit)
                    out.rgba.push_back(v & (1 << bit) ? 0xff000000 : 0xffffffff);
            }
            at += used;
            written += n;
        }
    }
    out.width = 576;
    out.height = 720;
    return true;
}
bool unpack(const Bytes& b, size_t at, size_t end, size_t limit, Bytes& page)
{
    while (at < end) {
        unsigned c = b[at++], mode = c >> 6, n = (c & 63) + 1;
        unsigned input = mode == 0 ? n : mode == 2 ? 4 : 1, output = mode >= 2 ? n * 4 : n;
        if (input > end - at || output > limit - page.size())
            return false;
        for (unsigned i = 0; i < output; ++i)
            page.push_back(b[at + i % input]);
        at += input;
    }
    return true;
}
void shrScreen(const Bytes& page, DiskFilePreview& out)
{
    out.width = 640;
    out.height = 200;
    out.aspect = 1.6f;
    out.rgba.resize(640 * 200);
    vidhd::renderShrPage(page.data(), out.rgba.data());
}
bool dream(const Bytes& b, DiskFilePreview& out)
{
    if (b.size() <= 17 || !sig(b, b.size() - 11,
                               "\x0a"
                               "DreamWorld",
                               11))
        return false;
    size_t footer = b.size() - 17;
    if (word(b, footer) != 0)
        return false;
    // [D] CiderPress II FileConv/Gfx/SuperHiRes_DreamGrafix.cs:45 (SIZE_256_COLOR)
    // and SuperHiRes-notes.md:249-256 @ v1.2.0 (c3ef1359): a 256-colour stream
    // unpacks to 33 280 bytes, the SHR page then 512 unused ones. Unpack it
    // whole — an LZW string may straddle offset 32 768 — and keep the page.
    // CiderPress II wants exactly 33 280; POM2 takes any length from the page
    // up to that and refuses only a stream that runs past it.
    constexpr size_t kStream = 33280;
    std::array<unsigned, 4096> parent{};
    std::array<uint8_t, 4096> suffix{}, stack{};
    Bytes page;
    unsigned width = 9, next = 258, last = 0, first = 0;
    bool previous = false;
    for (size_t bit = 0; bit + width <= footer * 8 && page.size() < kStream;) {
        unsigned code = 0;
        for (unsigned j = 0; j < width; ++j, ++bit)
            code |= ((b[bit / 8] >> (bit % 8)) & 1u) << j;
        if (code == 257)
            break;
        if (code == 256) {
            width = 9;
            next = 258;
            previous = false;
            continue;
        }
        if (!previous) {
            if (code >= 256)
                return false;
            page.push_back(code);
            first = last = code;
            previous = true;
            continue;
        }
        if (code > next)
            return false;
        unsigned curr = code, depth = 0;
        if (curr == next) {
            stack[depth++] = first;
            curr = last;
        }
        while (curr >= 258) {
            if (curr >= next || depth >= stack.size() - 1)
                return false;
            stack[depth++] = suffix[curr];
            curr = parent[curr];
        }
        if (curr >= 256 || depth >= stack.size() || depth + 1 > kStream - page.size())
            return false;
        first = curr;
        stack[depth++] = uint8_t(curr);
        while (depth)
            page.push_back(stack[--depth]);
        if (next < 4096) {
            parent[next] = last;
            suffix[next++] = uint8_t(first);
        }
        if (next == (1u << width) && width < 12)
            ++width;
        last = code;
    }
    if (page.size() < 32768)
        return false;
    page.resize(32768);
    shrScreen(page, out);
    return true;
}
bool paintAnimation(const Bytes& b, DiskFilePreview& out)
{
    constexpr unsigned records = 0x800c;
    if (b.size() < records)
        return false;
    const auto lengthAt = [&](size_t at) { return word(b, at) | (size_t(word(b, at + 2)) << 16); };
    size_t len = lengthAt(0x8008);
    if (len <= 4)
        len = lengthAt(0x8000);
    if (len < 4 || (len - 4) % 4 || len - 4 > b.size() - records)
        return false;
    Bytes page(b.begin(), b.begin() + 32768);
    const int ticks = word(b, 0x8004);
    const auto frame = [&]() {
        if (out.frameDelayMs.empty()) {
            shrScreen(page, out);
            out.animation.swap(out.rgba);
        } else
            out.shrFrames.insert(out.shrFrames.end(), page.begin(), page.end());
        const int64_t n = out.frameDelayMs.size();
        const auto endMs = [ticks](int64_t index) { return (index * ticks * 1000 + 30) / 60; };
        out.frameDelayMs.push_back(int(endMs(n + 1) - endMs(n)));
    };
    frame();
    for (size_t i = records; i < records + len - 4; i += 4) {
        unsigned offset = word(b, i);
        if (!offset) {
            if (out.frameDelayMs.size() >= 1024) {
                out.message = "Showing the first 1024 frames.";
                out.animationPlays = 1;
                break;
            }
            frame();
        } else {
            if (offset >= 32767)
                return false;
            page[offset] = b[i + 2];
            page[offset + 1] = b[i + 3];
        }
    }
    out.rgba.clear();
    return true;
}
bool preferred(const Bytes& b, DiskFilePreview& out)
{
    bool found = false;
    for (size_t block = 0; block < b.size();) {
        if (b.size() - block < 5)
            return false;
        size_t length = word(b, block) | (size_t(word(b, block + 2)) << 16);
        unsigned n = b[block + 4];
        if (length < 5 + n || length > b.size() - block)
            return false;
        size_t end = block + length, data = block + 5 + n;
        if (n == 4 && sig(b, block + 5, "MAIN", 4)) {
            if (found || end - data < 8)
                return false;
            unsigned mode = word(b, data), dots = word(b, data + 2), tables = word(b, data + 4);
            unsigned groups = mode & 128 ? 4 : 2, stride = (dots + groups - 1) / groups;
            if (!dots || dots > groups * 160 || !tables || tables > 16 || end - data < 8 + 32 * tables)
                return false;
            size_t dir = data + 6 + 32 * tables;
            unsigned lines = word(b, dir);
            if (!lines || lines > 4096 || end - dir < 2 + 4 * lines)
                return false;
            size_t packed = dir + 2 + 4 * lines;
            out.width = dots * (groups == 4 ? 1 : 2);
            out.height = lines;
            out.aspect = float(dots) * (mode & 128 ? 0.5f : 1.f) / lines;
            out.rgba.resize(size_t(out.width) * lines);
            for (unsigned y = 0; y < lines; ++y) {
                unsigned count = word(b, dir + 2 + 4 * y), scb = word(b, dir + 4 + 4 * y);
                Bytes row;
                if (count > end - packed || (scb & 15) >= tables ||
                    !unpack(b, packed, packed + count, stride, row))
                    return false;
                // [D] CiderPress II FileConv/Gfx/SuperHiRes_APF.cs:395-399 @ v1.2.0
                // (c3ef1359): a line one byte short is seen "on images with an odd
                // number of pixels"; its last byte is repeated.
                if (row.size() + 1 == stride && !row.empty())
                    row.push_back(row.back());
                if (row.size() != stride)
                    return false;
                std::array<uint32_t, 640> expanded{};
                vidhd::renderShrRow(scb, b.data() + data + 6 + 32 * (scb & 15), row.data(), stride,
                                    expanded.data());
                std::copy_n(expanded.begin(), out.width, out.rgba.begin() + y * out.width);
                packed += count;
            }
            if (packed != end)
                return false;
            found = true;
        }
        block = end;
    }
    return found;
}
// A PNG whose pixel data inflates past what its header says: the decoder
// grows its buffer for as long as the data goes on (4 MB for one pixel gave
// 877 MB).
bool pngOverflows(const Bytes& b)
{
    const auto big = [&](size_t at) {
        return size_t(b[at]) << 24 | size_t(b[at + 1]) << 16 | size_t(b[at + 2]) << 8 | b[at + 3];
    };
    if (b.size() < 33)
        return false;
    // The decoder also takes a chunk before IHDR (an iPhone's CgBI, its data
    // not a zlib stream): the size is then not where it is read below.
    if (!sig(b, 12, "IHDR", 4))
        return true;
    const size_t w = big(16), h = big(20), depth = b[24], colour = b[25];
    const size_t channels = colour == 2 ? 3 : colour == 4 ? 2 : colour == 6 ? 4 : 1;
    const auto rows = [&](size_t width, size_t height) {
        return width && height ? height * ((width * channels * depth + 7) / 8 + 1) : size_t(0);
    };
    size_t expected = rows(w, h);
    if (b[28]) {                                   // Adam7's seven passes
        static constexpr uint8_t x0[] = {0, 4, 0, 2, 0, 1, 0}, y0[] = {0, 0, 4, 0, 2, 0, 1};
        static constexpr uint8_t dx[] = {8, 8, 4, 4, 2, 2, 1}, dy[] = {8, 8, 8, 4, 4, 2, 2};
        expected = 0;
        for (int p = 0; p < 7; ++p)
            expected += rows((w + dx[p] - 1 - x0[p]) / dx[p], (h + dy[p] - 1 - y0[p]) / dy[p]);
    }
    Bytes packed, raw;
    for (size_t at = 8; at + 12 <= b.size();) {
        const size_t length = big(at);
        if (length > b.size() - at - 12)
            break;
        if (sig(b, at + 4, "IDAT", 4))
            packed.insert(packed.end(), b.begin() + long(at) + 8, b.begin() + long(at + 8 + length));
        at += length + 12;
    }
    std::string error;
    return !zlibstream::decompress(packed.data(), packed.size(), expected, raw, error) &&
           error.find("past its stated size") != error.npos;
}
} // namespace
bool previewGraphic(unsigned type, unsigned aux, const std::string& name, const Bytes& b,
                    DiskFilePreview& out)
{
    // A standard SHR page starts directly with pixels. Any signature can
    // occur there, including a complete image header.
    if (type == 0xc1 && !aux && b.size() == 32768) {
        out.format = "Super Hi-Res (VidHD)";
        shrScreen(b, out);
        return true;
    }
    const bool bmp = sig(b, 0, "BM", 2);
    const bool png = sig(b, 0, "\x89PNG\r\n\x1a\n", 8);
    const bool jpeg = sig(b, 0, "\xff\xd8\xff", 3);
    int w, h, channels;
    const bool rasterHeader = (bmp || png || jpeg) && b.size() <= 32 * 1024 * 1024 &&
        stbi_info_from_memory(b.data(), int(b.size()), &w, &h, &channels);
    const bool namedBmp = name.size() >= 4 && name.compare(name.size() - 4, 4, ".BMP") == 0;
    bool good = false;
    if (sig(b, 0, "GIF87a", 6) || sig(b, 0, "GIF89a", 6)) {
        out.format = "GIF";
        good = gif(b, out);
    } else if (png || jpeg || (bmp && (rasterHeader || namedBmp))) {
        out.format = png ? "PNG" : jpeg ? "JPEG" : "BMP";
        if (rasterHeader && w > 0 && h > 0 && uint64_t(w) * h <= 8 * 1024 * 1024 &&
            !(png && pngOverflows(b))) {
            std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
                stbi_load_from_memory(b.data(), int(b.size()), &w, &h, &channels, 4), stbi_image_free);
            if (pixels) {
                out.width = w;
                out.height = h;
                out.rgba.resize(size_t(w) * h);
                std::memcpy(out.rgba.data(), pixels.get(), out.rgba.size() * 4);
                good = true;
            }
        }
    } else if (type == 0xc1 && !aux) {
        out.format = "Super Hi-Res (VidHD)";
    } else if (type == 0xc0 && aux == 0x8005 && b.size() > 17 && word(b, b.size() - 17) == 0) {
        out.format = "DreamGrafix (256-color SHR)";
        good = dream(b, out);
    } else if (type == 0xc2 && aux == 0) {
        out.format = "Paintworks SHR animation";
        good = paintAnimation(b, out);
    } else if (type == 0xc0 && aux <= 2) {
        Bytes page;
        if (aux == 2) {
            out.format = "Apple Preferred Format";
            good = preferred(b, out);
        } else if (aux == 1) {
            out.format = "Super Hi-Res PackBytes";
            if (unpack(b, 0, b.size(), 32768, page) && page.size() == 32768) {
                shrScreen(page, out);
                good = true;
            }
        } else {
            out.format = "Paintworks";
            // [B] FTN $C0/$0000 (Nov 1988, text layer): palette +$000, background +$020,
            // 16 patterns +$022, packed data from +$222; the unpacked page may
            // be longer than one screen. [D] CiderPress II
            // FileConv/Gfx/SuperHiRes_Paintworks.cs:82-83 @ v1.2.0: some files
            // unpack a little past 396 rows. POM2 shows every whole 160-byte
            // row (up to 4096) and drops a partial last one.
            if (b.size() > 0x222 && unpack(b, 0x222, b.size(), 160 * 4096, page) && page.size() >= 160) {
                out.width = 640;
                out.height = int(page.size() / 160);
                out.aspect = 320.f / out.height;
                out.rgba.resize(size_t(out.height) * 640);
                for (int y = 0; y < out.height; ++y)
                    vidhd::renderShrRow(0, b.data(), page.data() + y * 160, 160, out.rgba.data() + y * 640);
                good = true;
            }
        }
    } else if ((b.size() >= 128 && !b[0] && sig(b, 65, "PNTG", 4)) ||
               (type != 4 && name.size() > 5 && name.compare(name.size() - 5, 5, ".PNTG") == 0) ||
               (type != 4 && name.size() > 4 && name.compare(name.size() - 4, 4, ".MAC") == 0)) {
        out.format = "MacPaint";
        if (b.size() >= 128 && !b[0] && sig(b, 65, "PNTG", 4)) {
            size_t len = (size_t(b[83]) << 24) | (size_t(b[84]) << 16) | (size_t(b[85]) << 8) | b[86];
            size_t extra = unsigned(b[120]) * 256 + b[121];
            size_t data = 128 + ((extra + 127) / 128) * 128;
            if (data <= b.size() && len <= b.size() - data)
                good = macPaint(b, data, data + len, out);
        } else
            good = macPaint(b, 0, b.size(), out);
    } else if (type == 0xf8 && (aux == 0xc313 || aux == 0xc323)) {
        // Eight process-ink combinations fit one 320-mode VidHD palette.
        const bool color = aux == 0xc323;
        out.format = color ? "Print Shop GS color clip" : "Print Shop GS monochrome clip";
        size_t length = color ? 3 * 572 : 572;
        if (b.size() >= length) {
            static constexpr uint32_t ink[] = {0xffffffff, 0xffff0000, 0xff0000ff, 0xffcc00cc,
                                               0xff00ffff, 0xff00ff00, 0xff0066ff, 0xff000000};
            size_t start = b.size() - length;
            out.width = 88;
            out.height = 52;
            out.aspect = 176.f / 156;
            for (unsigned dot = 0; dot < 88 * 52; ++dot) {
                unsigned value = 0;
                for (unsigned plane = 0; plane < (color ? 3u : 1u); ++plane)
                    value = (value << 1) | ((b[start + 572 * plane + dot / 8] >> (7 - dot % 8)) & 1);
                out.rgba.push_back(color ? ink[value] : value ? 0xff000000u : 0xffffffffu);
            }
            good = true;
        }
    } else if (type == 6 && (aux & 0xcfff) == 0x4800 && (b.size() == 572 || b.size() == 576)) {
        out.format = "Print Shop clip art";
        out.width = 88;
        out.height = 52;
        out.aspect = 176.f / 156;
        for (unsigned i = 0; i < 572; ++i)
            for (int bit = 7; bit >= 0; --bit)
                out.rgba.push_back(b[i] & (1 << bit) ? 0xff000000 : 0xffffffff);
        good = true;
    } else
        return false;
    if (!good) {
        out.animation.clear();
        out.shrFrames.clear();
        out.frameDelayMs.clear();
        out.rgba.clear();
        out.width = out.height = 0;
        out.message = "Invalid, incomplete or oversized picture.";
    }
    return true;
}
} // namespace pom2

// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "ExtendedPreview.h"
#include "ChatMauvePalette.h"
#include "hgrpaint/HgrPaintModel.h"
#include <algorithm>
#include <array>
namespace pom2
{
namespace
{
using Bytes = std::vector<uint8_t>;
struct InvalidDrawing {};
class Drawing
{
  protected:
    const Bytes& source;
    size_t vg_off = 0;
    unsigned vg_addr = 0;
    static constexpr bool vg_draw = true;
    static constexpr bool vg_bad = false;
    static constexpr uint8_t vg_bits[] = {1, 2, 4, 8, 16, 32, 64};
    unsigned budget = 4 * 1024 * 1024;
    [[noreturn]] void vg_invalid()
    {
        throw InvalidDrawing{};
    }
    void step()
    {
        if (!budget--)
            vg_invalid();
    }
    int vg_get()
    {
        step();
        return vg_off < source.size() ? source[vg_off++] : -1;
    }
    bool vg_seek(unsigned at)
    {
        if (at > source.size())
            vg_invalid();
        vg_off = at;
        return true;
    }
    unsigned address(unsigned y, unsigned c)
    {
        step();
        if (y >= 192 || c >= 80)
            vg_invalid();
        return hgrpaint::hgrByteOffset(0, y) + c / 2 + (c % 2) * 8192;
    }
    void vg_write(unsigned char value)
    {
        step();
        if (vg_addr < 0x4000 || vg_addr >= 0x8000)
            vg_invalid();
        page[vg_addr - 0x4000] = value;
    }
    uint8_t vg_rd(unsigned y, unsigned c)
    {
        return page[address(y, c)];
    }
    void vg_wr(unsigned y, unsigned c, uint8_t v)
    {
        page[address(y, c)] = v;
    }

  public:
    Bytes page;
    Drawing(const Bytes& b, uint8_t clear) : source(b), page(16384, clear) {}
};
class Dpc : public Drawing
{
  public:
    using Drawing::Drawing;
#include "../../third_party/a2fc-readers/dgmagi_decode.h"
};
class Pinball : public Drawing
{
  public:
    using Drawing::Drawing;
#include "../../third_party/a2fc-readers/pcsvw_decode.h"
};
bool movieMaker(const Bytes& b, DiskFilePreview& out)
{
    // MVMOVIE projects each source frame onto the 40 x 48 lo-res grid.
    size_t at = 0;
    const auto tag = [&](unsigned expected) -> size_t {
        if (b.size() - at < 3 || b[at] != expected)
            throw InvalidDrawing{};
        unsigned len = b[at + 1] + 256u * b[at + 2];
        at += 3;
        if (len > b.size() - at)
            throw InvalidDrawing{};
        return len;
    };
    if (tag(1) != 256)
        return false;
    size_t shapes = at;
    at += 256;
    std::array<std::array<uint8_t, 8192>, 2> planes{};
    for (unsigned plane = 0; plane < 2; ++plane) {
        size_t len = tag(2 + plane);
        if (len < 2)
            return false;
        unsigned start = b[at] + 256u * b[at + 1];
        if (start > 8192 || len - 2 > 8192 - start)
            return false;
        std::copy_n(b.begin() + at + 2, len - 2, planes[plane].begin() + start);
        at += len;
    }
    if (tag(6))
        return false;
    size_t length = tag(5), end = at + length;
    bool ended = false;
    const auto pixel = [&](unsigned plane, unsigned x, unsigned y) {
        auto row = planes[plane].data() + hgrpaint::hgrByteOffset(0, y);
        unsigned bit = x * 2, first = row[bit / 7], p = (first >> (bit % 7)) & 1;
        ++bit;
        p |= ((row[bit / 7] >> (bit % 7)) & 1) << 1;
        unsigned c = p == 0 ? 0 : p == 3 ? 15 : first & 128 ? (p == 2 ? 9 : 6) : (p == 2 ? 12 : 3);
        return video::kChatMauveLoResPalette[c];
    };
    struct Sprite {
        unsigned sx, sy, w, h;
        int x, y;
    };
    std::vector<Sprite> sprites;
    while (at < end) {
        unsigned cmd = b[at++];
        if (cmd < 16) {
            if (cmd * 3 > end - at || sprites.size() + cmd > 64)
                return false;
            for (unsigned i = 0; i < cmd; ++i) {
                unsigned id = b[at++];
                if (!id || id > 64)
                    return false;
                size_t p = shapes + (id - 1) * 4;
                if (b[p] >= 140 || b[p + 1] >= 192 || b[p + 2] > 140)
                    return false;
                int x = b[at++], y = b[at++];
                if (x >= 140)
                    x -= 256;
                sprites.push_back({b[p], b[p + 1], b[p + 2], b[p + 3], x, y});
            }
        } else if (cmd == 0x30) {
            if (out.frameDelayMs.size() >= 256)
                return false;
            size_t frame = out.animation.size();
            for (unsigned y = 0; y < 48; ++y)
                for (unsigned x = 0; x < 40; ++x)
                    out.animation.push_back(pixel(1, x * 7 / 2, y * 4));
            for (auto& sp : sprites)
                for (int y = 0; y < 48; ++y) {
                    int dy = y * 4 - sp.y;
                    if (dy < 0 || unsigned(dy) >= sp.h || sp.sy + dy >= 192)
                        continue;
                    for (int x = 0; x < 40; ++x) {
                        int dx = x * 7 / 2 - sp.x;
                        if (dx >= 0 && unsigned(dx) < sp.w && sp.sx + dx < 140)
                            out.animation[frame + y * 40 + x] = pixel(0, sp.sx + dx, sp.sy + dy);
                    }
                }
            sprites.clear();
            // A2FileCmd mvmovie starts at delay 4. Each key_wait unit runs
            // 256 x 256 keyboard polls (about 721926 cycles at 1.023 MHz).
            const int64_t n = out.frameDelayMs.size();
            const auto endMs = [](int64_t frame) { return (frame * 4 * 721926 + 511) / 1023; };
            out.frameDelayMs.push_back(int(endMs(n + 1) - endMs(n)));
            out.animationPlays = 1;
        } else if (cmd == 0xc0 && at == end && sprites.empty() && !out.frameDelayMs.empty())
            ended = true;
        else
            return false;
    }
    if (!ended || tag(0) || tag(7) || b.size() - at > 4)
        return false;
    out.width = 40;
    out.height = 48;
    out.aspect = 280.f / 192;
    return true;
}

} // namespace
bool previewAuthoredPicture(unsigned type, unsigned aux, const std::string& name, const Bytes& b,
                            DiskFilePreview& out)
{
    if (type != 6 || b.size() > 65535)
        return false;
    bool dpc = name.size() > 4 && name.compare(name.size() - 4, 4, ".DPC") == 0;
    bool pinball = aux == 0x4000 && name.size() > 3 && name.compare(name.size() - 3, 3, ".PB") == 0;
    bool movie =
        (aux == 0x6000 || !aux) && b.size() >= 265 && b[0] == 1 && b[1] == 0 && b[2] == 1 && b[259] == 2;
    if (!dpc && !pinball && !movie)
        return false;
    try {
        if (movie) {
            if (!movieMaker(b, out))
                throw InvalidDrawing{};
        } else if (dpc) {
            Dpc drawing(b, 255);
            drawing.vg_decode();
            out = previewDiskFile(true, 8, 0, drawing.page);
        } else {
            Pinball drawing(b, 0);
            drawing.vg_decode();
            drawing.page.resize(8192);
            out = previewDiskFile(true, 8, 0, drawing.page);
        }
    } catch (const InvalidDrawing&) {
        out = {};
        out.message = "Invalid or oversized drawing.";
    }
    out.format = movie ? "Movie Maker (40 x 48 preview)"
                 : dpc ? "Graphics Magician DHGR"
                       : "Pinball Construction Set (static)";
    return true;
}
} // namespace pom2

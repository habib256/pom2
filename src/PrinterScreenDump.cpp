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

// PrinterScreenDump implementation. See the header for why this synthesises a
// wire format rather than painting the page.

#include "PrinterScreenDump.h"

#include <algorithm>
#include <string>

namespace pom2 {

namespace {

constexpr uint8_t kEsc = 0x1B;

/// Rows of dots the head lays down in one pass. Nine wires exist, but the
/// bit-image protocol addresses eight — the ninth is the descender/underline
/// wire and takes no part in graphics.
constexpr int kBandRows = 8;

/// Rec. 601 luma, the same weighting POM2's mono display modes use, so a
/// screen that looks light on screen prints light.
inline int luminance(uint32_t abgr)
{
    // Apple2Display packs 0xAABBGGRR (RGBA little-endian, R in the low
    // byte — see MainWindow's screenshot swizzle). This used to decode
    // 0xAARRGGBB, landing the 77/256 red weight on BLUE and the 28/256
    // blue weight on RED: HGR orange (true luma ≈134) computed ≈90 and
    // vanished from the dump, medium blue (≈121) computed ≈164 and
    // printed as ink. Mono/text screens (r==g==b) masked the swap.
    const int r = static_cast<int>(abgr & 0xFF);
    const int g = static_cast<int>((abgr >> 8) & 0xFF);
    const int b = static_cast<int>((abgr >> 16) & 0xFF);
    return (r * 77 + g * 151 + b * 28) >> 8;
}

/// Four ASCII digits, which is how the C. Itoh family spells a count.
void pushCount4(std::vector<uint8_t>& out, int n)
{
    n = std::max(0, std::min(9999, n));
    out.push_back(static_cast<uint8_t>('0' + (n / 1000) % 10));
    out.push_back(static_cast<uint8_t>('0' + (n / 100) % 10));
    out.push_back(static_cast<uint8_t>('0' + (n / 10) % 10));
    out.push_back(static_cast<uint8_t>('0' + n % 10));
}

/// Two ASCII digits — `ESC T nn`, line spacing in nn/144 in.
void pushCount2(std::vector<uint8_t>& out, int n)
{
    n = std::max(0, std::min(99, n));
    out.push_back(static_cast<uint8_t>('0' + (n / 10) % 10));
    out.push_back(static_cast<uint8_t>('0' + n % 10));
}

int rasterStride(const uint32_t* pixels, int w, int h, int stride)
{
    if (!pixels || w <= 0 || h <= 0) return 0;
    if (stride == 0) return w;
    return stride >= w ? stride : 0;
}

double litFraction(const uint32_t* pixels, int w, int h, int stride, int threshold)
{
    uint64_t lit = 0;
    for (int y = 0; y < h; ++y) {
        const uint32_t* row = pixels + static_cast<size_t>(y) * stride;
        for (int x = 0; x < w; ++x)
            if (luminance(row[x]) >= threshold) ++lit;
    }
    return static_cast<double>(lit) / (static_cast<double>(w) * static_cast<double>(h));
}

// [B] C. Itoh 8510 User Manual, edition of February 1982 (November's is
// numbered otherwise), §7-10 pp. 67–68, and NEC PC-8023A-C Apple
// supplement §2.2. The pitch must match both the fitter and the stream.
struct Pitch { char command; int dpi; };
Pitch graphicsPitch(int width, DumpHead head)
{
    if (head == DumpHead::Prowriter) {
        if (width <= 640) return {'N', 80};
        if (width <= 768) return {'E', 96};
        if (width <= 1088) return {'Q', 136};
        return {'P', 160};
    }
    if (width <= 576) return {'n', 72};
    if (width <= 768) return {'E', 96};
    if (width <= 1152) return {'p', 144};
    return {'P', 160};
}

} // namespace

bool screenDumpWouldInvert(const uint32_t* pixels, int w, int h, int stride,
                           const ScreenDumpOptions& opt)
{
    if (!opt.autoInvert) return opt.invert;
    stride = rasterStride(pixels, w, h, stride);
    if (stride == 0) return false;
    // A mostly-lit screen is a text screen (or an inverse-video one): print
    // the DARK pixels, or the page comes out almost solid black and the
    // ribbon pays for it.
    return litFraction(pixels, w, h, stride, opt.threshold) > 0.5;
}

ScreenDumpFrame fitScreenDump(const uint32_t* pixels, int w, int h, DumpHead head)
{
    ScreenDumpFrame f;
    if (!pixels || w <= 0 || h <= 0) return f;
    // A card that repeats its lines (the VidHD's 200 as 1000): one of each.
    const int step = h >= 800 ? h / 200 : 1;
    f.w = w;
    f.h = h / step;
    for (int y = 0; y < f.h; ++y)
        f.px.insert(f.px.end(), pixels + static_cast<std::ptrdiff_t>(y) * step * w,
                    pixels + static_cast<std::ptrdiff_t>(y) * step * w + w);
    const int line = head == DumpHead::EpsonK60 ? 480 : head == DumpHead::EpsonStar ? 960 : 1280;
    while (f.w > line) {
        const int half = f.w / 2;
        std::vector<uint32_t> narrow(static_cast<std::size_t>(half) * static_cast<std::size_t>(f.h));
        for (int y = 0; y < f.h; ++y)
            for (int x = 0; x < half; ++x) {
                const uint32_t* two = f.px.data() + static_cast<std::ptrdiff_t>(y) * f.w + x * 2;
                narrow[static_cast<std::size_t>(y) * static_cast<std::size_t>(half) + static_cast<std::size_t>(x)] =
                    luminance(two[1]) > luminance(two[0]) ? two[1] : two[0];
            }
        f.px = std::move(narrow);
        f.w = half;
    }
    // The size it prints at: 72 lines an inch, and the density the builders
    // pick for the width. Each line counts twice where that comes nearer the
    // monitor's 4:3.
    const double dpi = head == DumpHead::EpsonK60 ? 60
        : head == DumpHead::EpsonStar ? (f.w <= 576 ? 72 : f.w <= 720 ? 90 : 120)
                                      : graphicsPitch(f.w, head).dpi;
    if ((f.w / dpi) / (f.h / 72.0) > 1.9) {
        std::vector<uint32_t> tall;
        tall.reserve(f.px.size() * 2);
        for (int y = 0; y < f.h; ++y)
            for (int twice = 0; twice < 2; ++twice)
                tall.insert(tall.end(), f.px.begin() + static_cast<std::ptrdiff_t>(y) * f.w,
                            f.px.begin() + static_cast<std::ptrdiff_t>(y + 1) * f.w);
        f.px = std::move(tall);
        f.h *= 2;
    }
    return f;
}

void buildScreenDumpImageWriter(const uint32_t* pixels, int w, int h,
                                int stride, const ScreenDumpOptions& opt,
                                std::vector<uint8_t>& out, DumpHead head)
{
    stride = rasterStride(pixels, w, h, stride);
    if (stride == 0 || w > 9999) return;    // four ASCII digits

    const bool invert = screenDumpWouldInvert(pixels, w, h, stride, opt);

    const bool prowriter = head == DumpHead::Prowriter;
    out.push_back(kEsc);
    out.push_back(graphicsPitch(w, head).command);
    // Forward feed for the bands when the guest left `ESC r` on.
    if (opt.restoreReverse) { out.push_back(kEsc); out.push_back('f'); }
    // The carriage stops 8" from home whatever the margin (printBitGraph;
    // [B] ImageWriter II TR p. 184 "Printed Line Length: 8 inches maximum",
    // text layer), so the picture starts at home: margin 000, then a CR to
    // bring the head there (it feeds a line if the CR auto-feeds).
    if (opt.restoreLeftColumn > 0) {
        for (uint8_t b : {kEsc, uint8_t('L'), uint8_t('0'), uint8_t('0'), uint8_t('0'), uint8_t('\r')})
            out.push_back(b);
    }

    // 16/144 in = 8 dots at 72 dpi — exactly one band, so consecutive bands
    // abut with no white seam and no overlap.
    const uint8_t feed[2] = { kEsc, 'T' };

    for (int bandTop = 0; bandTop < h; bandTop += kBandRows) {
        // One column byte per horizontal pixel.
        out.push_back(kEsc);
        out.push_back(prowriter ? 'S' : 'G');
        pushCount4(out, w);

        for (int x = 0; x < w; ++x) {
            uint8_t col = 0;
            for (int bit = 0; bit < kBandRows; ++bit) {
                const int y = bandTop + bit;
                if (y >= h) break;              // last band is short
                const uint32_t px = pixels[static_cast<size_t>(y) * stride + x];
                bool on = luminance(px) >= opt.threshold;
                if (invert) on = !on;
                // Bit 0 is the TOP dot of the band on this family — the
                // opposite of Epson's ESC *, which is why the two protocols
                // cannot share a packer without a flag.
                if (on) col |= static_cast<uint8_t>(1u << bit);
            }
            out.push_back(col);
        }

        out.push_back(feed[0]);
        out.push_back(feed[1]);
        pushCount2(out, 16);
        // Not CR LF: under Auto line feed (the default) that pair is read as
        // "the guest sends its own line feeds" and latches the auto feed off
        // for good, so after a dump a CR-only guest overprinted every line
        // (bug hunt 2026-12-19). `US '1'` feeds one line and returns the
        // carriage ([B] ImageWriter II Technical Reference Table 5-11 p. 71;
        // [C] the IW II ROM $3748, which never consults the "LF after CR"
        // switch for it). No `ESC F 0000`: the printer ignores a target that
        // is not to the right.
        out.push_back(0x1F);
        out.push_back('1');
    }

    // ESC T persists until ESC A/B/T, a reset or power-off: put the guest's
    // own spacing back (the caller's, ImageWriter::lineSpacing144), or the
    // 6 lpi default when it gave none — left alone, the next text job
    // printed at 1/9" lines; reset to 6 lpi, a guest at 8 lpi lost its own.
    out.push_back(kEsc);
    if (opt.restoreSpacing144 >= 0 && opt.restoreSpacing144 <= 99) {
        out.push_back('T');
        out.push_back(static_cast<uint8_t>('0' + opt.restoreSpacing144 / 10));
        out.push_back(static_cast<uint8_t>('0' + opt.restoreSpacing144 % 10));
    } else {
        out.push_back('A');
    }
    if (opt.restoreReverse) { out.push_back(kEsc); out.push_back('r'); }
    // Pitch persists as well: the `ESC n/E/p/P` above chose the graphics
    // density, and left alone it became the next text job's pitch — a
    // listing after the dump printed at 9 cpi (72 columns to the 8" line), or
    // proportional after a Videx-wide dump. Only the caller knows the pitch
    // that was in effect (ImageWriter::pitchCommand()).
    static constexpr char kPitchCommands[] = "nNEeqQpP";
    if (opt.restorePitch != 0 &&
        std::char_traits<char>::find(kPitchCommands, 8,
                                     static_cast<char>(opt.restorePitch))) {
        out.push_back(kEsc);
        out.push_back(opt.restorePitch);
    }
    // The margin last: its column counts in the pitch just restored.
    if (opt.restoreLeftColumn > 0 && opt.restoreLeftColumn < 140) {
        out.push_back(kEsc);
        out.push_back('L');
        out.push_back(static_cast<uint8_t>('0' + opt.restoreLeftColumn / 100));
        out.push_back(static_cast<uint8_t>('0' + opt.restoreLeftColumn / 10 % 10));
        out.push_back(static_cast<uint8_t>('0' + opt.restoreLeftColumn % 10));
    }
    if (opt.formFeed) out.push_back(0x0C);
}

void buildScreenDumpEpson(const uint32_t* pixels, int w, int h, int stride,
                          const ScreenDumpOptions& opt,
                          std::vector<uint8_t>& out,
                          EpsonDumpCmd cmd)
{
    stride = rasterStride(pixels, w, h, stride);
    if (stride == 0 || w > 65535) return;   // two binary bytes

    const bool invert = screenDumpWouldInvert(pixels, w, h, stride, opt);

    // ESC * mode 5 is 72 dpi — one screen pixel per dot, so the aspect ratio
    // survives, the same reasoning as `ESC n` on the C. Itoh side.
    constexpr uint8_t kMode72Dpi = 5;

    for (int bandTop = 0; bandTop < h; bandTop += kBandRows) {
        out.push_back(kEsc);
        if (cmd == EpsonDumpCmd::K60) {
            // The one graphics command every ESC/P head has had since 1980.
            // 60 dpi rather than 72, so the picture comes out ~20 % wider —
            // which is what an MX-80 actually did with a 72-dpi-minded
            // driver, and better than the alternative of `ESC *` printing
            // its own data bytes as a screenful of text.
            out.push_back('K');
        } else {
            out.push_back('*');
            // 72 dpi holds 576 dots on the FX's 8" line; 90 dpi (mode 6) 720,
            // 120 dpi (mode 1) 960, 240 dpi (mode 3) 1920 (FX vol. 2 App. B).
            out.push_back(w <= 576 ? kMode72Dpi : w <= 720 ? uint8_t(6)
                                                : w <= 960 ? uint8_t(1) : uint8_t(3));
        }
        // TWO BINARY BYTES, low first — not four ASCII digits.
        out.push_back(static_cast<uint8_t>(w & 0xFF));
        out.push_back(static_cast<uint8_t>((w >> 8) & 0xFF));

        for (int x = 0; x < w; ++x) {
            uint8_t col = 0;
            for (int bit = 0; bit < kBandRows; ++bit) {
                const int y = bandTop + bit;
                if (y >= h) break;
                const uint32_t px = pixels[static_cast<size_t>(y) * stride + x];
                bool on = luminance(px) >= opt.threshold;
                if (invert) on = !on;
                // Bit 7 is the TOP dot here — the opposite of ESC G.
                if (on) col |= static_cast<uint8_t>(0x80u >> bit);
            }
            out.push_back(col);
        }

        // 24/216 in = 8 dots at 72 dpi, so bands abut. ESC 3 takes ONE raw
        // byte, where the C. Itoh ESC T takes two ASCII digits. The `ESC K`
        // heads (the MX generation) get the same pitch as `ESC A 8`, 8/72 in:
        // [B] the bare MX-80 has no `ESC 3` (MX-80 Type II manual p. 56), and
        // its parameter 24 is CAN there, which may cancel the buffered band.
        out.push_back(kEsc);
        if (cmd == EpsonDumpCmd::K60) { out.push_back('A'); out.push_back(8); }
        else                          { out.push_back('3'); out.push_back(24); }
        // LF alone: on this head it returns to the margin and feeds. A CR
        // before it latched the Auto line feed off (see the C. Itoh loop).
        out.push_back('\n');
    }

    // ESC 3 persists: restore the 1/6" default (ESC 2) for the next text.
    out.push_back(kEsc);
    out.push_back('2');
    if (opt.formFeed) out.push_back(0x0C);
}

} // namespace pom2

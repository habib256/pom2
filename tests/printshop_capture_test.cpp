// SPDX-License-Identifier: GPL-3.0-or-later
#include "ImageWriter.h"
#include "ResourcePaths.h"
#include "Sha256.h"
#include "Utf8Path.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

int main()
{
    const char* named = std::getenv("POM2_PRINTSHOP_CAPTURE");
    const std::string path = named ? named : pom2::findResource("disks_5.4/dsk/printshop-color-testpage.bin");
    if (path.empty()) return 77;
    std::ifstream file(pom2::fsPath(path), std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), {});
    if (bytes.size() != 2097 || pom2::sha256Hex(bytes.data(), bytes.size()) !=
        "2871a11c8eb12f5b3545807daa84954cde6ebae314131a3033f845efd539b287") return 1;
    pom2::ImageWriter printer(160);
    printer.setDotShape(pom2::ImageWriter::DotShape::Square);
    printer.setRibbon(pom2::ImageWriter::Ribbon::FourColour);
    printer.printBytes(bytes.data(), bytes.size());
    const auto& page = printer.currentPage();
    std::array<int, 8> counts{};
    for (uint8_t pixel : page.pix)
        if (pixel & 31) ++counts[pixel >> 5];
    for (size_t i = 0; i < counts.size(); ++i)
        std::printf("band %zu: %d pixels\n", i, counts[i]);
    const std::array<int, 8> expected{0, 1973, 1458, 0, 5714, 0, 0, 0};
    // Independent Casso c57c591 PrintRaster: 1280 columns at 160 dpi,
    // eight pins sampled at rows 24,26,...,38 on its 144 dpi vertical grid.
    // Compare each colour pass in its own coordinates; the default POM2
    // carriage-return feed moves the paper between passes.
    const std::array<const char*, 3> strikes = {
        "6f3e2ef45a1f598cff1d55041ba3a71f1a2f6aacf183f5e878e2afd82d4ae39c",
        "e6937ef6440bcd9df39cbd5ed1c2cb565e18ddf968cafa70af42bea8caa205fa",
        "8ca89151a3815d6e6d14a177bde14039aacb2d1e69d7fde45d184c3af1159711"};
    const std::array<int,3> bands = {4,1,2};
    for (unsigned pass=0; pass<bands.size(); ++pass) {
        std::vector<uint8_t> mask;
        for (int pin=0; pin<8; ++pin) {
            const int y = int(std::lround(160 * (0.5 + (pass+1)/6.0 + pin/72.0)));
            for (int x=0; x<1280; ++x) {
                const auto pixel = page.pix[y*page.w + 40+x];
                mask.push_back((pixel & 31) && (pixel >> 5) == bands[pass]);
            }
        }
        if (pom2::sha256Hex(mask.data(), mask.size()) != strikes[pass]) return 1;
    }
    // With SW1-8 explicitly off, all three passes share the same paper origin
    // in both interpreters. Sample the combined ribbon planes in strike order.
    pom2::ImageWriter manualFeed(160);
    manualFeed.setAutoFeed(false);
    manualFeed.setDotShape(pom2::ImageWriter::DotShape::Square);
    manualFeed.setRibbon(pom2::ImageWriter::Ribbon::FourColour);
    manualFeed.printBytes(bytes.data(), bytes.size());
    const auto& combined = manualFeed.currentPage();
    std::vector<uint8_t> native;
    for (int pin = 0; pin < 8; ++pin) {
        const int row = int(std::lround(160 * (1.0 / 6 + pin / 72.0)));
        for (int x = 0; x < 1280; ++x) {
            const uint8_t pixel = combined.pix[row * combined.w + 40 + x];
            const unsigned ink = pixel & 31 ? pixel >> 5 : 0;
            native.push_back(uint8_t(((ink & 4) >> 1) | ((ink & 3) << 2)));
        }
    }
    if (pom2::sha256Hex(native.data(), native.size()) !=
        "fc52d9b9fcf7bc07fce86251cafed8a3645a5a189874f059ac3d278e38595a00") return 1;
    std::vector<uint8_t> rgb;
    rgb.reserve(page.pix.size() * 3);
    for (uint8_t pixel : page.pix) {
        uint8_t r, g, b;
        printer.indexToRgb(pixel, r, g, b);
        rgb.insert(rgb.end(), {r, g, b});
    }
    if (pom2::sha256Hex(rgb.data(), rgb.size()) !=
        "74e4df1eb653d54d8096f41ce232515e813769420b64f21ee9a180e917e80524") return 1;
    return counts == expected && !printer.completedPageCount() ? 0 : 1;
}

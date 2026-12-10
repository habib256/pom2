// SPDX-License-Identifier: GPL-3.0-or-later
#include "ImageWriter.h"
#include "Sha256.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>

int main()
{
    const char* path = std::getenv("POM2_PRINTSHOP_CAPTURE");
    if (!path) return 77;
    std::ifstream file(path, std::ios::binary);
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

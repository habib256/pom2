// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <fstream>
#include <iterator>

inline int hgrpaint::HgrPaintEditorTestAccess::typeCases()
{
    int count = 0, failed = 0;
    for (const char* path : {"fonts/DejaVuSans.ttf", "fonts/DejaVuSansMono.ttf"}) {
        std::ifstream file(path, std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), {});
        std::string error;
        auto face = PaintFont::parseTrueType(std::move(bytes), error);
        if (!face) { std::fprintf(stderr, "%s %s\n", path, error.c_str()); return 1; }
        for (int mode : {0, 2}) for (char ch : std::string(".,jWg")) {
            auto prepare = [&](E& e, int target) {
                e.switchPage(target, false);
                e.tool = E::Tool::Text;
                e.fontChoice = FontSource::File;
                e.fontKind = E::FontKind::TrueType;
                e.fontFace = face;
                e.applyTextFont();
                e.textBuf[0] = ch;
                e.textBuf[1] = 0;
                return e.fitTextToPage(ch);
            };
            for (std::string route : {"flip", "GR", "DLGR", "roundtrip", "cross"}) {
                E ref(nullptr), e(nullptr);
                const int target = route == "cross" ? 2 - mode : mode;
                bool ok = prepare(ref, target) && prepare(e, mode);
                e.focusTextInput = false;
                if (route == "GR" || route == "DLGR")
                    e.switchPage(route == "GR" ? 1 : 3, false);
                if (route == "roundtrip") e.switchPage(2 - mode, false);
                e.switchPage(target, true);
                const auto* g = ref.textFont.glyph(ch);
                if (!g || !ok) return 1;
                // Build the expected page from the raster, bypassing caret and layout.
                const auto blank = e.shadow;
                auto expected = blank;
                for (int y = 0; y < g->h; ++y) for (int x = 0; x < g->w; ++x) {
                    if (!g->lit(x, y)) continue;
                    int px = (ref.logicalW() - g->w) / 2 + x;
                    int py = (kHiresHeight - g->h) / 2 + y;
                    if (target == 2) plotDhgrPixel(expected.data(), px, py, 15);
                    else plotPage(expected.data(), px, py, HgrColor::White);
                }
                ok = expected != blank && !e.focusTextInput && e.fontPx == ref.fontPx &&
                     e.textX == ref.textX && e.textHomeX == ref.textHomeX && e.textY == ref.textY;
                e.stampText(e.textBuf, HgrColor::White);
                ok &= e.shadow == expected;
                e.doUndo();
                ok &= e.shadow == blank;
                e.doRedo();
                ok &= e.shadow == expected;
                std::printf("%03d %s %s %s mode%d %c\n", ++count, ok ? "PASS" : "FAIL",
                            route.c_str(), path, mode, ch);
                failed += !ok;
            }
        }
    }
    return count == 100 && !failed ? 0 : 1;
}

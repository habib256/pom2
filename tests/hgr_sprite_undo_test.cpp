// POM2 — GPL-3.0-or-later
#include "TestTempPath.h"
#include "hgrsprite/HgrSpriteEditor.h"
#include "hgrsprite/HgrSpriteAsmExport.h"
#include "hgrsprite/HgrSpriteLayout.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

namespace hgrsprite {
namespace {
using Write = std::pair<uint16_t, uint8_t>;

uint16_t stampAddress(bool secondPage, int col, int row)
{
    return static_cast<uint16_t>((secondPage ? 0x4000 : 0x2000) +
                                 hgrpaint::hgrByteOffset(col * 7, row));
}

struct StampHost : hgrpaint::IHgrPaintHost {
    std::vector<Write> writes;
    std::string saved;
    bool inBatch = false;
    int batches = 0;

    void beginBatch() override { assert(!inBatch); inBatch = true; }
    void endBatch() override { assert(inBatch); inBatch = false; ++batches; }
    void pokeByte(uint16_t addr, uint8_t value) override
    {
        assert(inBatch);
        writes.emplace_back(addr, value);
    }
    void renderHgrPage(const uint8_t*, uint32_t*, bool, bool) override {}
    bool loadImage(const std::string&, uint16_t, std::string&) override { return false; }
    bool saveImage(const std::string&, uint16_t, int, std::string&) override { return false; }
    bool savePng(const std::string&, const uint32_t*, int, int, std::string&) override { return false; }
    bool saveBytes(const std::string&, const void* data, std::size_t size, std::string&) override
    {
        saved.assign(static_cast<const char*>(data), size);
        return true;
    }
};
} // namespace

struct HgrSpriteEditorTestAccess {
    static void testPivotStamp()
    {
        struct Case {
            int width, height, pivotX, pivotY, col, row;
            bool secondPage, doubleSize, palette;
            std::vector<uint8_t> shape, expected;
            int firstCol, firstRow, visibleCols;
        };
        const Case cases[] = {
            // The default pivot keeps the original byte-aligned stamp.
            {1, 1, 0, 0, 8, 80, false, false, false,
             {0x41}, {0x41}, 8, 80, 1},
            // A three-dot pivot moves two source bytes across three destination bytes.
            {2, 2, 3, 1, 2, 3, true, false, true,
             {0x41, 0x41, 0x04, 0x02}, {0x90, 0x98, 0x88, 0xc0, 0xa0, 0x00}, 1, 2, 3},
            // Top and left clipping remove pixels before the page origin.
            {2, 3, 3, 1, 0, 0, false, false, false,
             {0x7f, 0x7f, 0x09, 0x4c, 0x12, 0x02}, {0x41, 0x09, 0x22, 0x00}, 0, 0, 2},
            // Both the pivot and shape scale at x2, with a partial last row and byte.
            {2, 3, 1, 1, 39, 191, true, true, false,
             {0x3b, 0x40, 0x14, 0x00, 0x7f, 0x7f}, {0x60, 0x73, 0x60, 0x73, 0x00, 0x4c}, 38, 189, 2},
        };
        for (const auto& test : cases) {
            StampHost host;
            HgrSpriteEditor editor(&host);
            editor.wBytes_ = test.width;
            editor.hRows_ = test.height;
            editor.frames_[0].geo = {test.pivotX, test.pivotY, 0, 0, 0, 0};
            editor.destByteCol_ = test.col;
            editor.destRow_ = test.row;
            editor.page2_ = test.secondPage;
            editor.mag2_ = test.doubleSize;
            editor.palGroup1_ = test.palette;
            stamp(test.shape.data(), test.width, test.height, 0, 0,
                  [&](int off, uint8_t value) { editor.scratch[off] = value; });
            const auto before = editor.scratch;
            editor.stampToPage();
            assert(editor.scratch == before && host.batches == 1 && !host.inBatch);

            std::vector<Write> expected;
            for (size_t i = 0; i < test.expected.size(); ++i) {
                const int col = test.firstCol + static_cast<int>(i % test.visibleCols);
                const int row = test.firstRow + static_cast<int>(i / test.visibleCols);
                expected.emplace_back(stampAddress(test.secondPage, col, row), test.expected[i]);
            }
            std::sort(expected.begin(), expected.end());
            std::sort(host.writes.begin(), host.writes.end());
            assert(host.writes == expected && "the stamp wrote different live page bytes");
        }

        StampHost host;
        HgrSpriteEditor editor(&host);
        editor.wBytes_ = 2;
        editor.hRows_ = 1;
        editor.frames_[0].geo.px = 3;
        editor.destByteCol_ = 2;
        editor.destRow_ = 20;
        editor.page2_ = true;
        editor.scratch[0] = editor.scratch[1] = 0x41;
        std::vector<uint8_t> live(65536, 0x7f);
        editor.stampToPage(&live);
        // The shifted footprint replaces all covered bits, including clear dots.
        // Dots outside it share the first and last byte and survive the stamp.
        const std::vector<Write> expected = {
            {stampAddress(true, 1, 20), 0x1f},
            {stampAddress(true, 2, 20), 0x18},
            {stampAddress(true, 3, 20), 0x78},
        };
        assert(host.writes == expected);
        assert(live == std::vector<uint8_t>(65536, 0x7f));
    }

    static std::array<int, 6> geometry(const HgrSpriteEditor::Frame& frame)
    {
        const auto& g = frame.geo;
        return {g.px, g.py, g.x, g.y, g.w, g.h};
    }

    static void testWalkingFrames()
    {
        StampHost host;
        HgrSpriteEditor e(&host);
        // Keep the planted foot fixed across differently cropped walk frames.
        e.wBytes_ = 1;
        e.hRows_ = 8;
        e.frames_[0].geo = {2,7,1,1,5,7};
        hgrpaint::plotPage(e.scratch.data(), 2, 7, hgrpaint::HgrColor::White);
        e.addFrame(false);
        e.wBytes_ = 3;
        e.hRows_ = 12;
        e.frames_[1].geo = {13,11,8,2,9,10};
        hgrpaint::plotPage(e.scratch.data(), 13, 11, hgrpaint::HgrColor::White);
        e.destByteCol_ = 38;
        e.destRow_ = 190;
        for (bool page : {false,true}) {
            e.page2_ = page;
            for (int i : {0,1}) {
                e.parkFrame();
                e.activateFrame(i);
                host.writes.clear();
                std::vector<uint8_t> ram(65536, 0);
                e.stampToPage(&ram);
                for (const auto& write : host.writes) ram[write.first] = write.second;
                assert(ram[stampAddress(page,38,190)] == 1);
                const auto shape = e.scratch;
                std::fill(e.scratch.begin(), e.scratch.end(), 0);
                e.grabFromPage(ram);
                assert(e.scratch == shape);
            }
        }
    }

    static void testGeometryProject()
    {
        using hgrpaint::HgrColor;
        HgrSpriteEditor editor(nullptr);
        editor.wBytes_ = 40;
        editor.hRows_ = 3;
        editor.frames_[0].geo = {259, 1, 256, 0, 20, 3};
        hgrpaint::plotPage(editor.scratch.data(), 259, 1, HgrColor::White);
        const auto first = geometry(editor.frames_[0]);
        editor.addFrame(true);
        assert(editor.current_ == 1 && geometry(editor.frames_[1]) == first);
        assert(hgrpaint::pixelOn(editor.scratch.data(), 259, 1));

        editor.wBytes_ = 2;
        editor.frames_[1].geo = {4, 2, 6, 0, 3, 2};
        editor.frames_[1].ticks = 7;
        editor.mag2_ = true;
        editor.beginStroke();
        assert(editor.recordPlot(13, 2, HgrColor::White));
        editor.commitStroke();
        const auto second = geometry(editor.frames_[1]);
        const auto project = editor.encodeProject();
        assert(project.compare(0, 6, "P2SPR2") == 0);
        constexpr char firstGeometry[] = "\x03\x01\x01\x00\x00\x01\x00\x00\x14\x00\x03\x00";
        assert(project.compare(16, 12, firstGeometry, 12) == 0);

        constexpr size_t secondGeometry = 10 + 6 + 12 + 40 * 3 + 6;
        std::string outsidePivot = project;
        outsidePivot[secondGeometry] = char(14);
        std::string outsideBox = project;
        outsideBox[secondGeometry + 8] = char(9);
        const auto before = editor.scratch;
        const auto historySize = editor.undo.size();
        assert(!editor.decodeProject(project.substr(0, secondGeometry + 11)));
        assert(!editor.decodeProject(outsidePivot));
        assert(!editor.decodeProject(outsideBox));
        assert(editor.current_ == 1 && editor.scratch == before && editor.undo.size() == historySize);
        assert(geometry(editor.frames_[1]) == second);

        HgrSpriteEditor restored(nullptr);
        assert(restored.decodeProject(project));
        assert(restored.current_ == 1 && restored.frames_.size() == 2 && restored.mag2_);
        assert(restored.frames_[1].ticks == 7 && geometry(restored.frames_[1]) == second);
        assert(hgrpaint::pixelOn(restored.scratch.data(), 13, 2));
        assert(restored.encodeProject() == project);
        restored.parkFrame();
        restored.activateFrame(0);
        assert(geometry(restored.frames_[0]) == first);
        assert(hgrpaint::pixelOn(restored.scratch.data(), 259, 1));

        constexpr char legacy[] = "P2SPR1" "\x01\x00\x16\x03" "\x02\x02\x05\x03\x01\x02" "\x81\x02\x04\x88";
        assert(restored.decodeProject(std::string(legacy, sizeof legacy - 1)));
        assert(restored.frames_.size() == 1 && restored.current_ == 0);
        assert((geometry(restored.frames_[0]) == std::array<int, 6>{}));
        assert(restored.wBytes_ == 2 && restored.hRows_ == 2 && restored.palGroup1_);
        assert(restored.fps_ == 22 && restored.loop_ && restored.bounce_ && restored.frames_[0].ticks == 5);
        std::array<uint8_t, 4> pixels{};
        extract(restored.scratch.data(), 0, 0, 2, 2, pixels.data());
        assert((pixels == std::array<uint8_t, 4>{0x81, 0x02, 0x04, 0x88}));
    }

    static void testGeometryExports()
    {
        StampHost host;
        HgrSpriteEditor editor(&host);
        editor.frames_[0].geo = {4, 3, 2, 4, 5, 3};
        editor.addFrame(true);
        editor.frames_[1].geo = {3, 5, 4, 2, 6, 9};
        editor.mag2_ = true;
        editor.allFrames_ = true;
        editor.phaseMode_ = 0;
        const auto assertGeometry = [](const std::string& source, const std::string& label,
                                       const std::vector<uint8_t>& expected) {
            const auto symbols = parseSpritesAsm(source, 12);
            const auto found = std::find_if(symbols.begin(), symbols.end(), [&](const auto& symbol) {
                return symbol.name == label;
            });
            assert(found != symbols.end() && found->bytes == expected);
        };
        const std::vector<uint8_t> first{0xfc, 0xff, 0xfd, 0xff, 0xfe, 0xff, 0x01, 0, 0x05, 0, 0x03, 0};
        const std::vector<uint8_t> doubled{0xfa, 0xff, 0xf6, 0xff, 0x02, 0, 0xfa, 0xff, 0x0c, 0, 0x12, 0};
        size_t asmCost = 0, measured = 0, rawCost = 0;
        const auto source = editor.exportTables(asmCost, false);
        assertGeometry(source, "sprite_f0_geo", first);
        assertGeometry(source, "sprite_f1_geo", doubled);
        assert(editor.exportTables(measured, true).empty() && measured == asmCost);
        editor.format_ = 3;
        const auto raw = editor.exportTables(rawCost, false);
        assert(raw.size() == rawCost && asmCost == rawCost + 24);

        assert(editor.performFileAction(HgrSpriteEditor::FileAction::ExportAsm, "unused.asm"));
        assertGeometry(host.saved, "sprite_x2_geo", doubled);
    }

    static void testSheetFile()
    {
        // Opaque white followed by transparent black.
        constexpr unsigned char png[] = {
            0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0x00,0x00,0x00,0x0d,
            0x49,0x48,0x44,0x52,0x00,0x00,0x00,0x02,0x00,0x00,0x00,0x01,
            0x08,0x06,0x00,0x00,0x00,0xf4,0x22,0x7f,0x8a,0x00,0x00,0x00,
            0x0e,0x49,0x44,0x41,0x54,0x78,0x9c,0x63,0xf8,0x0f,0x04,0x0c,
            0x40,0x00,0x00,0x19,0xef,0x03,0xfd,0x6c,0xc8,0x94,0x08,0x00,
            0x00,0x00,0x00,0x49,0x45,0x4e,0x44,0xae,0x42,0x60,0x82,
        };
        HgrSpriteEditor editor(nullptr);
        const auto before = editor.encodeProject();
        const auto path = pom2test::tempDir() /
            ("pom2-sheet-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".png");
        {
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char*>(png), sizeof png);
            assert(out.good());
        }
        assert(editor.performFileAction(HgrSpriteEditor::FileAction::LoadSheet, path.u8string()));
        std::filesystem::remove(path);
        assert(editor.sheetOpen_ && editor.encodeProject() == before);
        editor.sheet_.cellW = 1;
        std::vector<HgrSpriteEditor::Frame> frames;
        assert(editor.sliceSheet(frames) && frames.size() == 2);
        assert(frames[0].image[0] == 1 && frames[1].image[0] == 0);
        assert(!editor.loadSheet(path.u8string()) && editor.encodeProject() == before);
    }

    static void testSheetSlicing()
    {
        HgrSpriteEditor editor(nullptr);
        auto& sheet = editor.sheet_;
        sheet.width = 22;
        sheet.height = 8;
        sheet.cellW = 8;
        sheet.cellH = 2;
        sheet.gapX = 2;
        sheet.gapY = 1;
        sheet.startX = sheet.startY = 1;
        sheet.threshold = 128;
        sheet.rgba.assign(size_t(sheet.width) * sheet.height * 4, 0);
        const auto pixel = [&](int x, int y, const std::array<uint8_t, 4>& rgba) {
            std::copy(rgba.begin(), rgba.end(), sheet.rgba.begin() + 4 * (y * sheet.width + x));
        };
        pixel(8, 1, {128, 0, 0, 255});   // x=7 occupies the second HGR byte.
        pixel(1, 2, {0, 255, 0, 128});   // Threshold includes an equal value.
        pixel(2, 2, {0, 0, 255, 127});   // Alpha puts this below the threshold.
        pixel(3, 2, {255, 255, 255, 0}); // A fully transparent white pixel is clear.
        pixel(11, 1, {0, 255, 0, 255});
        pixel(18, 2, {0, 0, 128, 255});
        pixel(3, 5, {255, 255, 255, 255});
        pixel(9, 1, {255, 255, 255, 255});  // Horizontal gutter.
        pixel(1, 3, {255, 255, 255, 255});  // Vertical gutter.
        pixel(21, 1, {255, 255, 255, 255}); // Incomplete cell at the right edge.
        pixel(1, 7, {255, 255, 255, 255});  // Incomplete cell at the bottom edge.

        const std::array<uint8_t, 4> expected[] = {
            {0, 1, 1, 0}, {1, 0, 0, 1}, {0, 0, 4, 0}, {0, 0, 0, 0},
        };
        std::vector<HgrSpriteEditor::Frame> frames;
        for (const bool columns : {false, true}) {
            sheet.columns = columns;
            assert(editor.sliceSheet(frames) && frames.size() == 4);
            for (size_t i = 0; i < frames.size(); ++i) {
                const auto& frame = frames[i];
                assert(frame.width == 2 && frame.rows == 2 && frame.ticks == 1);
                assert(!frame.doubled && !frame.dhgr && !frame.palette);
                assert((geometry(frame) == std::array<int, 6>{}));
                std::array<uint8_t, 4> bytes{};
                extract(frame.image.data(), 0, 0, 2, 2, bytes.data());
                const size_t order = columns ? ((i % 2) * 2 + i / 2) : i;
                assert(bytes == expected[order]);
            }
        }

        sheet.source = 2;  // Alpha includes a black opaque dot.
        pixel(1,1,{0,0,0,255});
        assert(editor.sliceSheet(frames) && (frames[0].image[0] & 1));
        sheet.source = 1;
        assert(editor.sliceSheet(frames) && (frames[0].image[0] & 1));
        assert(!hgrpaint::pixelOn(frames[0].image.data(),3,1));
        sheet.rgba.pop_back();
        assert(!editor.sliceSheet(frames));
        sheet = {};
        sheet.width = 65;
        sheet.height = sheet.cellW = sheet.cellH = 1;
        sheet.rgba.assign(65 * 4, 255);
        assert(!editor.sliceSheet(frames));
        sheet.width = 64;
        sheet.rgba.resize(64 * 4);
        assert(editor.sliceSheet(frames) && frames.size() == 64);
        sheet.startX = sheet.width;
        assert(!editor.sliceSheet(frames));
    }

    static void studio()
    {
        using hgrpaint::HgrColor;
        HgrSpriteEditor e(nullptr);
        e.beginStroke();
        e.recordPlot(0, 0, HgrColor::White);
        e.commitStroke();
        e.addFrame(true);
        assert(e.current_ == 1 && e.scratch[0] == 1 && e.undo.empty());
        e.beginStroke();
        e.recordPlot(6, 0, HgrColor::White);
        e.commitStroke();
        e.frames_[1].ticks = 3;
        e.fps_ = 12;
        auto project = e.encodeProject();
        e.doUndo();
        assert(e.scratch[0] == 1);
        e.parkFrame();
        e.activateFrame(0);
        e.doUndo();
        assert(e.scratch[0] == 0);
        assert(!e.decodeProject(project.substr(0, project.size()-1)));
        assert(!e.decodeProject(project+"x"));
        assert(e.scratch[0] == 0 && e.current_ == 0);
        assert(e.decodeProject(project) && e.scratch[0] == 65 && e.current_ == 1);
        assert(e.frames_[1].ticks == 3 && e.fps_ == 12 && e.encodeProject() == project);

        for (int n = 0; n < 7; ++n) {
            const auto v = shiftSprite({0xc1, 0x02}, 1, 2, n, 7, false);
            assert(v.pixels.size() == 4 && v.mask.size() == 4);
            for (int i = 0; i < 14; ++i) {
                const int bit = 1 << (i%7);
                const bool on = i == n || i == n+6;
                assert(bool(v.pixels[i/7] & bit) == on);
                assert(bool(v.mask[i/7] & bit) != on);
                assert(bool(v.pixels[2+i/7] & bit) == (i == n+1));
            }
            assert(v.pixels[0] & 128);
        }
        for (int n = 0; n < 14; ++n) {
            auto v = shiftSprite({0x81,0}, 2, 1, n, 14, true);
            const int dot = n%7 + (n&1);
            assert((v.pixels[dot/7] & (1 << (dot%7))) && (v.pixels[dot/7] & 128));
            assert((7*(n/7)+dot)%2 == 0);
            for (int b = 0; b < 21; ++b)
                assert(bool(v.mask[b/7] & (1 << (b%7))) == (b < n%7 || b >= n%7+14));
        }
        assert(shiftSprite({}, 1, 1, 0, 7, false).pixels.empty());
        e.allFrames_ = true;
        size_t cost;
        e.format_ = 3;
        const auto raw = e.exportTables(cost, false);
        assert(raw.size() == cost && cost == 2*7*3*16*2);
        for (int i = 0; i < 3; ++i) {
            e.format_ = i;
            auto source = e.exportTables(cost, false);
            assert(source.find(i == 2 ? "\nsprite_f1s6m\n" : "sprite_f1_s6_mask") != std::string::npos);
            assert(source.find(i == 0 ? ".byte" : i == 1 ? "!byte" : "DFB") != std::string::npos);
        }
        // Merlin takes 13 characters: no label longer, and none twice.
        {
            std::snprintf(e.asmName_, sizeof e.asmName_, "%s", "a_very_long_name");
            e.format_ = 2;
            std::istringstream lines(e.exportTables(cost, false));
            std::set<std::string> labels;
            for (std::string line; std::getline(lines, line);) {
                if (line.empty() || line[0] == ' ' || line[0] == ';') continue;
                assert(line.size() <= 13 && labels.insert(line).second);
            }
            assert(labels.size() == 2 * 7 * 2);
            std::snprintf(e.asmName_, sizeof e.asmName_, "%s", "sprite");
        }
        hgrpaint::PaintClip c;
        c.w = 8; c.h = 1;
        c.px.assign(8, HgrColor::Black);
        c.px[7] = HgrColor::Blue;
        e.editSelection(c, true);
        assert(e.frames_.size() == 3 && e.wBytes_ == 2 && e.hRows_ == 1);
        assert(e.page2_ && e.palGroup1_ && e.scratch[1] == 1 && e.takeFocusRequest());
        assert(!e.takeFocusRequest());
        // White has no hue: the frame's palette is bit 7 of the bytes copied.
        for (int bit7 : {0, 1}) {
            c.px[6] = c.px[7] = HgrColor::White;
            c.pal.assign(8, static_cast<int8_t>(bit7));
            e.editSelection(c, true);
            assert(e.palGroup1_ == (bit7 != 0));
        }
    }

    static void testEmptyLoad()
    {
        HgrSpriteEditor editor(nullptr);
        editor.beginStroke();
        assert(editor.recordPlot(0, 0, hgrpaint::HgrColor::White));
        editor.commitStroke();
        const auto before = editor.scratch;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto path = pom2test::tempDir() /
                          ("pom2-empty-sprite-" + std::to_string(stamp) + ".hgrspr");
        { std::ofstream file(path, std::ios::binary); assert(file.good()); }
        editor.performFileAction(HgrSpriteEditor::FileAction::LoadSprite, path.u8string());
        assert(editor.scratch == before && editor.status.find("empty") != std::string::npos);
        { std::ofstream file(path, std::ios::binary); file.put('\x02'); assert(file.good()); }
        editor.performFileAction(HgrSpriteEditor::FileAction::LoadSprite, path.u8string());
        std::filesystem::remove(path);
        assert(editor.scratch[0] == 0x02 && editor.scratch[1] == 0x00);
        editor.doUndo();
        assert(editor.scratch == before);
    }

    static void testGrabbedPalette()
    {
        HgrSpriteEditor editor(nullptr);
        editor.wBytes_ = 3;
        editor.hRows_ = 1;
        editor.destByteCol_ = editor.destRow_ = 0;
        std::vector<uint8_t> memory(65536, 0);
        memory[0x2000] = 0x81;
        memory[0x2001] = 0x80; // Palette flag alone is still an empty shape byte.
        memory[0x2002] = 0x02;
        editor.grabFromPage(memory);
        const auto grabbed = editor.scratch;
        std::vector<uint8_t> bytes;
        int width = 0, height = 0;
        editor.palGroup1_ = false;
        editor.buildSpriteBytes(bytes, width, height);
        assert(width == 3 && height == 1);
        assert((bytes == std::vector<uint8_t>{0x01, 0x00, 0x02}) &&
               "Violet/Green selector left grabbed Blue/Orange palette bits set");
        editor.palGroup1_ = true;
        editor.buildSpriteBytes(bytes, width, height);
        assert((bytes == std::vector<uint8_t>{0x81, 0x00, 0x82}));
        editor.palGroup1_ = false;
        editor.buildSpriteBytes(bytes, width, height);
        assert((bytes == std::vector<uint8_t>{0x01, 0x00, 0x02}));
        assert(editor.scratch == grabbed); // Output selection leaves the source intact.
    }

    // PAINT-1 (bug hunt 2026-11-01 round 3): Ctrl+Z while the pencil is still
    // down. The undo used to reverse the PREVIOUS stroke and leave this one
    // open; its recorded old values were then stale, and undoing it later
    // put back the pixels the first undo had removed.
    static void testUndoMidDrag()
    {
        using hgrpaint::HgrColor;
        HgrSpriteEditor editor(nullptr);
        const auto blank = editor.scratch;
        editor.beginStroke();
        assert(editor.recordPlot(0, 0, HgrColor::White));
        editor.commitStroke();
        const auto first = editor.scratch;
        // Second stroke, button still held, over the SAME byte.
        editor.beginStroke();
        editor.dragging = true;
        assert(editor.recordPlot(1, 0, HgrColor::White));
        const auto second = editor.scratch;
        editor.doUndo();   // Ctrl+Z mid-drag
        assert(!editor.dragging && "the open drag was not closed");
        assert(editor.scratch == first && "Ctrl+Z mid-drag did not undo the open stroke");
        editor.doUndo();
        assert(editor.scratch == blank && "the earlier stroke came back wrong");
        editor.doRedo();
        editor.doRedo();
        assert(editor.scratch == second);

        // A bulk op during a drag keeps the drag's pixels as their own group.
        editor.beginStroke();
        editor.dragging = true;
        assert(editor.recordPlot(3, 0, HgrColor::White));
        const auto beforeClear = editor.scratch;
        editor.transformClear();
        editor.doUndo();
        assert(editor.scratch == beforeClear);
        editor.doUndo();
        assert(editor.scratch == second && "the drag's pixels left the history");
    }

    // Bug hunt 2026-11-18 (deferred): the canvas drew one quad per pixel, and
    // a draw list holds 16384 of them where the renderer has no vertex offset
    // (the browser build). It draws one rect per run of lit pixels now; pin
    // that the runs ARE the picture, and the worst case the budget is for.
    static void testCanvasRuns()
    {
        using hgrpaint::HgrColor;
        HgrSpriteEditor editor(nullptr);
        editor.wBytes_ = 40;
        editor.hRows_ = 192;
        std::vector<HgrSpriteEditor::LitRun> runs;
        editor.litRuns(runs);
        assert(runs.empty());

        // A solid row crosses every byte boundary as ONE run.
        for (int x = 0; x < 280; ++x)
            hgrpaint::plotPage(editor.scratch.data(), x, 5, HgrColor::White);
        hgrpaint::plotPage(editor.scratch.data(), 3, 7, HgrColor::White);
        hgrpaint::plotPage(editor.scratch.data(), 4, 7, HgrColor::White);
        hgrpaint::plotPage(editor.scratch.data(), 279, 7, HgrColor::White);
        editor.litRuns(runs);
        assert(runs.size() == 3);
        assert(runs[0].x0 == 0 && runs[0].x1 == 280 && runs[0].y == 5);
        assert(runs[1].x0 == 3 && runs[1].x1 == 5 && runs[1].y == 7);
        assert(runs[2].x0 == 279 && runs[2].x1 == 280 && runs[2].y == 7);

        // Region only: a pixel outside W x H is not part of the sprite.
        editor.wBytes_ = 1;
        editor.hRows_ = 5;
        editor.litRuns(runs);
        assert(runs.empty());
        // ... and a run is cut at the region's right edge.
        editor.hRows_ = 6;
        editor.litRuns(runs);
        assert(runs.size() == 1 && runs[0].x0 == 0 && runs[0].x1 == 7);

        // The worst case, a full-size checkerboard: 140 runs on each of 192
        // rows. More than one draw list can take as quads, which is why
        // renderCanvas switches to a single textured quad past its budget.
        editor.wBytes_ = 40;
        editor.hRows_ = 192;
        for (int off = 0; off < static_cast<int>(editor.scratch.size()); ++off)
            editor.scratch[static_cast<size_t>(off)] = 0;
        for (int y = 0; y < 192; ++y)
            for (int x = y & 1; x < 280; x += 2)
                hgrpaint::plotPage(editor.scratch.data(), x, y, HgrColor::White);
        editor.litRuns(runs);
        assert(runs.size() == 140u * 192u);
        // Every lit pixel is in exactly one run, and no dark one is.
        size_t lit = 0;
        for (const auto& r : runs) {
            for (int x = r.x0; x < r.x1; ++x)
                assert(hgrpaint::pixelOn(editor.scratch.data(), x, r.y));
            lit += static_cast<size_t>(r.x1 - r.x0);
        }
        assert(lit == 140u * 192u);
    }

    static void run()
    {
        testGrabbedPalette();
        testUndoMidDrag();
        testCanvasRuns();
        HgrSpriteEditor editor(nullptr);
        using hgrpaint::HgrColor;
        // Preserve an existing pixel alongside the new stroke in the same byte.
        hgrpaint::plotPage(editor.scratch.data(), 6, 0, HgrColor::White);
        const auto before = editor.scratch;
        editor.beginStroke();
        for (const int x : {0, 1, 2})
            for (const int y : {0, 1})
                assert(editor.recordPlot(x, y, HgrColor::White));
        editor.commitStroke();
        const auto drawn = editor.scratch;
        assert(drawn != before);
        for (int repeat = 0; repeat < 2; ++repeat) {
            editor.doUndo();
            assert(editor.scratch == before && "undo left part of the pencil stroke behind");
            editor.doRedo();
            assert(editor.scratch == drawn);
        }
        // Eraser strokes also touch a byte repeatedly and must reverse cleanly.
        editor.beginStroke();
        for (const int x : {0, 1, 2})
            assert(editor.recordPlot(x, 0, HgrColor::Black));
        editor.commitStroke();
        editor.doUndo();
        assert(editor.scratch == drawn);
        // Bulk edits record one edit per byte and share the same replay path.
        editor.transformClear();
        editor.doUndo();
        assert(editor.scratch == drawn);
        assert(editor.redo.size() == 1);

        // A read error must preserve the picture and both history stacks.
        namespace fs = std::filesystem;
        const auto dir = pom2test::tempDir() /
            ("pom2-sprite-read-" + std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
        assert(fs::create_directory(dir));
        const auto undoCount = editor.undo.size();
        const auto redoCount = editor.redo.size();
        editor.performFileAction(HgrSpriteEditor::FileAction::LoadSprite, dir.string());
        assert(editor.scratch == drawn && "failed read overwrote the sprite");
        assert(editor.undo.size() == undoCount && editor.redo.size() == redoCount);
        assert(editor.status.find("Loaded") == std::string::npos);

        // A valid short file still loads and zero-pads the remaining region.
        const auto file = dir / "short.hgrspr";
        std::FILE* out = std::fopen(file.string().c_str(), "wb");
        assert(out);
        assert(std::fputc(0x42, out) != EOF);
        assert(std::fclose(out) == 0);
        editor.performFileAction(HgrSpriteEditor::FileAction::LoadSprite, file.string());
        const auto loaded = editor.snapshotRegion();
        assert(!loaded.empty() && loaded.front().second == 0x42);
        for (size_t i = 1; i < loaded.size(); ++i) assert(loaded[i].second == 0);
        editor.doUndo();
        assert(editor.scratch == drawn);
        fs::remove(file);
        fs::remove(dir);
    }
};
}

// The body layout (HgrSpriteLayout.h), 2026-11-29: docked as a ~465 px tab
// the canvases were ~85 px wide over an empty two thirds of the window. The
// inputs below are what the editor measures with POM2's fonts and theme
// (DejaVu Sans 14 px, Pom2Theme spacing) in a window W x 750 — the sizes
// tests/paint_ui_probe.cpp draws — so these are the decisions it makes there.
namespace {
using namespace hgrsprite::layout;

BodyMetrics metricsAt(float scale)
{
    BodyMetrics m;
    const bool big = scale > 1.2f;
    m.font = big ? 21.0f : 14.0f;
    m.spacingX = big ? 12.0f : 8.0f;
    m.spacingY = big ? 9.0f : 6.0f;
    m.scrollbar = big ? 18.0f : 12.0f;
    m.stampPaneW = big ? 318.0f : 212.0f;
    m.shapeTitleW = big ? 198.0f : 132.0f;     // "Black & white (shape)"
    m.colourTitleW = big ? 127.0f : 85.0f;     // "Colour (NTSC)"
    m.titleH = big ? 30.0f : 20.0f;
    m.canvasGap = big ? 24.0f : 16.0f;
    return m;
}

struct Case { float scale; int windowW; float bodyW, colH, belowWide, belowNarrow, toolBarW; };

// What the editor does with one frame's measures: plan, and plan again with
// the short titles when the long ones do not fit the column.
BodyPlan plan(const Case& c, BodyMetrics& m, int spriteW = 14, int spriteH = 16,
              int fixedCell = 0)
{
    m.toolBarW = c.toolBarW;
    if (needShortTitles(m, c.bodyW, spriteW)) {
        m.shapeTitleW = c.scale > 1.2f ? 57.0f : 38.0f;    // "Shape"
        m.colourTitleW = c.scale > 1.2f ? 59.0f : 40.0f;   // "Colour"
    }
    return planBody(m, c.bodyW, c.colH, c.belowWide, c.belowNarrow,
                    spriteW, spriteH, 2, 48, fixedCell);
}

void testBodyLayout()
{
    // bodyW / colH / below* / tool bar as measured (the 1.5 tool bar scrolls
    // up to 1000 px: 129 + its 18 px bar).
    const Case cases[] = {
        { 1.0f,  380,  360.0f, 566.0f, 35.0f, 278.0f,  87.0f },
        { 1.0f,  465,  445.0f, 566.0f, 35.0f, 202.0f,  87.0f },
        { 1.0f,  700,  680.0f, 622.0f, 35.0f, 118.0f,  87.0f },
        { 1.0f, 1000,  980.0f, 622.0f, 35.0f, 118.0f,  87.0f },
        { 1.0f, 1340, 1320.0f, 622.0f, 35.0f, 118.0f,  87.0f },
        { 1.5f,  380,  350.0f, 391.0f, 52.0f, 572.0f, 147.0f },
        { 1.5f,  465,  435.0f, 433.0f, 52.0f, 500.0f, 147.0f },
        { 1.5f,  700,  670.0f, 475.0f, 52.0f, 302.0f, 147.0f },
        { 1.5f, 1000,  970.0f, 517.0f, 52.0f, 176.0f, 147.0f },
        { 1.5f, 1340, 1310.0f, 559.0f, 52.0f, 176.0f, 129.0f },
    };
    for (const Case& c : cases) {
        BodyMetrics m = metricsAt(c.scale);
        const BodyPlan p = plan(c, m);
        const float w = fitWidth(m, p.columnW);
        const CanvasFit& f = p.fit;
        // Nothing wider than the column: no horizontal scroll bar, ever.
        assert(f.cell >= 2 && f.cell <= 48);
        if (f.stacked) assert(stackedWidth(m, f.cell, 14) + kSlack <= w);
        else           assert(sideBySideWidth(m, f.cell, 14) + kSlack <= w);
        // Side by side only when the two titles fit next to each other.
        assert(f.stacked || titlesSideBySide(m, w));
        // The pane holds the canvases (Fit grows it rather than overflow).
        assert(f.needH >= (f.stacked ? stackedHeight(m, f.cell, 16)
                                     : sideBySideHeight(m, f.cell, 16)));
        assert(f.paneH >= f.needH);
        // Wide leaves the Stamp pane its full width beside the column.
        if (p.wide) assert(p.columnW + m.stampPaneW + m.spacingX <= mainWidth(m, c.bodyW) + 0.5f);
        // A pure function: the same sizes give the same plan.
        BodyMetrics m2 = metricsAt(c.scale);
        const BodyPlan q = plan(c, m2);
        assert(q.wide == p.wide && q.fit.cell == f.cell && q.fit.stacked == f.stacked);
        // A cell chosen by hand is kept, the arrangement too, the pane is the room.
        BodyMetrics m3 = metricsAt(c.scale);
        const BodyPlan z = plan(c, m3, 14, 16, 30);
        assert(z.fit.cell == 30 && z.fit.stacked == f.stacked && z.wide == p.wide);
        std::printf("  %4d px  s%.1f  %-6s %-12s cell %2d -> shape canvas %3d x %3d\n",
                    c.windowW, c.scale, p.wide ? "wide" : "narrow",
                    f.stacked ? "stacked" : "side-by-side", f.cell, f.cell * 14, f.cell * 16);
    }
    auto at = [&](int i) { BodyMetrics m = metricsAt(cases[i].scale); return plan(cases[i], m); };
    // Scale 1.0. The docked column (465): narrow, the two canvases side by
    // side on the full width — 154 x 176 px each, not the 85 px they were.
    assert(!at(0).wide && at(0).fit.cell >= 8);
    assert(!at(1).wide && !at(1).fit.stacked && at(1).fit.cell >= 11);
    assert(at(1).fit.cell * 14 * 2 >= 0.8f * fitWidth(metricsAt(1.0f), at(1).columnW) &&
           "the two canvases leave most of the docked column's width unused");
    assert(!at(2).wide && at(2).fit.cell >= 16);
    assert(at(3).wide && at(3).fit.cell >= 16);          // today's arrangement
    assert(at(4).wide && at(4).fit.cell >= 30);
    // Scale 1.5: narrow up to 1000, stacked in the docked column (the titles
    // do not fit side by side), the short titles at 380; wide at 1340.
    {
        BodyMetrics m = metricsAt(1.5f);
        m.toolBarW = cases[5].toolBarW;
        assert(needShortTitles(m, cases[5].bodyW, 14));
        m.toolBarW = cases[6].toolBarW;
        assert(!needShortTitles(m, cases[6].bodyW, 14));
    }
    assert(!at(5).wide && at(5).fit.stacked && at(5).fit.cell >= 12);
    assert(!at(6).wide && at(6).fit.stacked && at(6).fit.cell >= 12);
    assert(!at(7).wide && !at(8).wide);
    assert(at(9).wide && at(9).fit.cell >= 24);

    for (const float sc : { 1.0f, 1.5f }) {
        // No hysteresis needed: wide/narrow is monotonic in the width, so a
        // resize crosses the threshold once and nothing can flicker.
        BodyMetrics m = metricsAt(sc);
        m.toolBarW = sc > 1.2f ? 129.0f : 87.0f;
        bool was = false;
        for (float bw = 200.0f; bw <= 2400.0f; bw += 1.0f) {
            const bool wide = isWide(m, bw, 14);
            assert(!(was && !wide) && "wide/narrow is not monotonic in the width");
            was = wide;
        }
        assert(was);
        // A wider sprite needs more room before it goes wide.
        assert(isWide(m, 1400.0f, 14) && !isWide(m, 1400.0f, 70));
    }
    // Font-relative, not pixels: every measure and the width x 1.5 -> the
    // same decision (away from the threshold itself, where the fixed 2 px
    // slack may tip it one way).
    for (float bw = 200.0f; bw <= 1600.0f; bw += 7.0f) {
        BodyMetrics a = metricsAt(1.0f), b = a;
        a.toolBarW = 87.0f;
        b.font *= 1.5f; b.spacingX *= 1.5f; b.spacingY *= 1.5f; b.scrollbar *= 1.5f;
        b.toolBarW = a.toolBarW * 1.5f; b.stampPaneW *= 1.5f; b.shapeTitleW *= 1.5f;
        b.colourTitleW *= 1.5f; b.titleH *= 1.5f; b.canvasGap *= 1.5f;
        if (isWide(a, bw - 3.0f, 14) != isWide(a, bw + 3.0f, 14)) continue;
        assert(isWide(a, bw, 14) == isWide(b, bw * 1.5f, 14));
    }
    // A sprite too wide for any cell in the column: the smallest cell, one
    // above the other (the narrower footprint).
    {
        BodyMetrics m = metricsAt(1.0f);
        const CanvasFit f = fitCanvases(m, 300.0f, 500.0f, 280, 192, 2, 48);
        assert(f.cell == 2 && f.stacked);
    }
    // The minimum cell yields to a long canvas: a 1 x 96 sprite is not
    // forced to 8 px a cell (768 px tall) when 2 already makes it 192.
    {
        const BodyMetrics m = metricsAt(1.0f);
        assert(minCell(m, 14, 16, 2, 48) == 8);
        assert(minCell(m, 7, 96, 2, 48) == 2);
    }
}
} // namespace

int main()
{
    using hgrsprite::parseSpritesAsm;
    const auto unrelated = parseSpritesAsm("shape_pat:\n.byteExtra $11\n.byte $22\n", 1);
    const auto oversized = parseSpritesAsm("bad_pat:\n.byte $11\n.byte $123\ngood_pat:\n.byte $23\n", 1);
    const auto inlineLabel = parseSpritesAsm("shape_pat: .byte $A, 188 ; pixels\r\n", 2);
    const bool exactDirective = unrelated.size() == 1 && unrelated[0].bytes == std::vector<uint8_t>{0x22};
    const bool rejectsOversized = oversized.size() == 1 && oversized[0].name == "good" &&
                                  oversized[0].bytes == std::vector<uint8_t>{0x23};
    const bool inlineData = inlineLabel.size() == 1 && inlineLabel[0].name == "shape" &&
                            inlineLabel[0].bytes == std::vector<uint8_t>{0x0A, 0xBC};
    if (!exactDirective) std::puts("FAIL: a different directive supplied sprite bytes");
    if (!rejectsOversized) std::puts("FAIL: a wide hex operand supplied sprite bytes");
    if (!inlineData) std::puts("FAIL: an inline label lost its sprite bytes");
    const uint8_t bytes[] = {0x0A, 0xBC};
    const auto roundTrip = parseSpritesAsm(hgrsprite::formatSpriteAsm("shape", 2, 1, bytes), 2);
    assert(roundTrip.size() == 1 && roundTrip[0].bytes == std::vector<uint8_t>(bytes, bytes + 2));
    hgrsprite::HgrSpriteEditorTestAccess::studio();
    hgrsprite::HgrSpriteEditorTestAccess::testPivotStamp();
    hgrsprite::HgrSpriteEditorTestAccess::testWalkingFrames();
    hgrsprite::HgrSpriteEditorTestAccess::testGeometryProject();
    hgrsprite::HgrSpriteEditorTestAccess::testGeometryExports();
    hgrsprite::HgrSpriteEditorTestAccess::testSheetFile();
    hgrsprite::HgrSpriteEditorTestAccess::testSheetSlicing();
    hgrsprite::HgrSpriteEditorTestAccess::testEmptyLoad();
    assert(exactDirective && rejectsOversized && inlineData);
    testBodyLayout();
    hgrsprite::HgrSpriteEditorTestAccess::run();
    std::puts("hgr_sprite_undo: OK");
}

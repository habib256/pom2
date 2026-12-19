// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "diskcommander/DiskFilePreview.h"
#include "hgrpaint/HgrConvert.h"
#include "hgrpaint/HgrPaintModel.h"

#include <algorithm>
#include <cassert>
#include <vector>

void checkPreviewFormats(const std::string& dir);
void checkPreviewMedia(const char* path);

int main(int argc, char** argv)
{
    if (argc == 3 && std::string(argv[1])=="--formats") checkPreviewFormats(argv[2]);
    if (argc == 2) checkPreviewMedia(argv[1]);
    using pom2::previewDiskFile;
    assert(previewDiskFile(true, 4, 0, {'A', '\r', '\n', 'B', '\r', 'C'}).text == "A\nB\nC");
    assert(previewDiskFile(false, 0, 0, {0xc1, 0x8d, 0xc2, 0, 0xc3}).text == "A\nB C");
    assert(previewDiskFile(true, 4, 0, std::vector<uint8_t>(70'000, 'A')).text.size() == 65536);

    const std::vector<uint8_t> applesoft{0x07, 0x08, 10, 0, 0xba, '1', 0, 0, 0};
    for (bool prodos : {false, true}) {
        assert(previewDiskFile(prodos, prodos ? 0xfc : 2, 0, applesoft).text == "10 PRINT 1\n");
        assert(previewDiskFile(prodos, prodos ? 0xfa : 1, 0,
                               {9, 5, 0, 0x4d, 0x36, 0xb9, 0xa8, 3, 1}).text.find("936") != std::string::npos);
    }
    // One byte after the terminator, as most SAVEd files have; code after an
    // Integer BASIC program, as Apple's service disk has.
    auto longer = applesoft;
    longer.push_back(0x0a);
    assert(previewDiskFile(true, 0xfc, 0, longer).text == "10 PRINT 1\n");
    const auto appended = previewDiskFile(true, 0xfa, 0,
                                          {9, 5, 0, 0x4d, 0x36, 0xb9, 0xa8, 3, 1, 0xa9, 0, 0x60});
    assert(appended.text.find("936") != std::string::npos && appended.message == "3 bytes follow the program.");
    assert(!previewDiskFile(true, 0xfc, 0, {0x07, 0x08, 10, 0, 0xba}).message.empty());
    assert(!previewDiskFile(true, 0xfa, 0, {5, 10, 0, 1}).message.empty());
    const std::vector<uint8_t> control{0x0a, 0x08, 10, 0, 0xba, '"', 0x04, '"', 0, 0, 0};
    assert(previewDiskFile(true, 0xfc, 0, control).text == "10 PRINT \"^D\"\n");

    std::vector<uint8_t> hgr(8192, 0x55);
    const auto screen = previewDiskFile(false, 4, 0x4000, hgr);
    assert(screen.width == 280 && screen.height == 192);
    assert(previewDiskFile(true, 6, 0x2000, hgr).rgba == screen.rgba);
    assert(previewDiskFile(false, 4, 0, hgr).rgba.empty());
    auto tagged = hgr;
    std::copy_n("POM1HGR", 8, tagged.end() - 8);
    assert(previewDiskFile(false, 4, 0, tagged).rgba == screen.rgba);
    assert(previewDiskFile(true, 6, 0, tagged).rgba == screen.rgba);
    hgr.resize(8184);
    assert(previewDiskFile(true, 8, 0, hgr).rgba == screen.rgba);
    assert(previewDiskFile(true, 6, 0x800, hgr).rgba.empty());

    // PackBytes: literal, repeat byte, repeat four-byte pattern, then a
    // four-byte run. These commands produce the same uniform HGR page.
    std::vector<uint8_t> packed{3, 0x55, 0x55, 0x55, 0x55, 0x43, 0x55, 0x81,
                                0x55, 0x55, 0x55, 0x55, 0xfb, 0x55};
    for (int i = 0; i < 31; ++i) {
        packed.push_back(0xff);
        packed.push_back(0x55);
    }
    // The initial commands expand to 256 bytes.
    assert(previewDiskFile(true, 8, 0x4000, packed).rgba == screen.rgba);
    auto overflow = packed;
    overflow.insert(overflow.end(), {0x40, 0x55});
    const auto rejected = previewDiskFile(true, 8, 0x4000, overflow);
    assert(rejected.rgba.empty() && rejected.message == "Invalid packed picture.");
    packed.pop_back();
    assert(previewDiskFile(true, 8, 0x4000, packed).rgba.empty());

    std::vector<uint8_t> dhgr(16384);
    std::fill_n(dhgr.begin(), 8192, 0x55);
    for (size_t i = 8192; i < dhgr.size(); ++i) dhgr[i] = static_cast<uint8_t>(i % 113);
    const auto doubleScreen = previewDiskFile(true, 8, 0, dhgr);
    assert(doubleScreen.width == 560 && doubleScreen.height == 192);
    uint32_t expected[560]{};
    const int row = hgrpaint::hgrByteOffset(0, 24);
    hgrpaint::dhgrDecodeScanlineRgb(dhgr.data() + row, dhgr.data() + 8192 + row, expected);
    assert(std::equal(expected, expected + 560, doubleScreen.rgba.data() + 560 * 24));

    auto trimmedBanks = dhgr;
    trimmedBanks.resize(8192 + 8184);
    assert(previewDiskFile(true, 8, 0, trimmedBanks).rgba == doubleScreen.rgba);
    trimmedBanks.erase(trimmedBanks.begin() + 8184, trimmedBanks.begin() + 8192);
    assert(previewDiskFile(true, 8, 0, trimmedBanks).rgba == doubleScreen.rgba);
    dhgr.resize(8192 + 8183);
    assert(previewDiskFile(true, 8, 0, dhgr).rgba.empty());

    // The type decides before the name, and a name alone claims nothing.
    using pom2::previewCatalogFile;
    const std::vector<uint8_t> page(8192, 0x55);
    const std::vector<uint8_t> note{'H', 'E', 'L', 'L', 'O'};
    assert(!previewCatalogFile("ProDOS", 8, 0x2000, "BBROS.LOGO", page).rgba.empty());
    assert(previewCatalogFile("ProDOS", 0xfc, 0x801, "LOGO", applesoft).format == "Applesoft BASIC");
    for (const char* name : {"MACROS.MAC", "MAC", "TO.DO"})
        assert(previewCatalogFile("ProDOS", 4, 0, name, note).text == "HELLO");
    for (const char* name : {"HELLO.S", "HELLO.ASM", "NOTES.TXT", "README.MD"})
        assert(previewCatalogFile("ProDOS", 0xb0, 0, name, note).text == "HELLO");   // SRC
    assert(previewCatalogFile("ProDOS", 4, 0, "NOTES", {'D', 'G', 'R', '!'}).text == "DGR!");
    assert(!previewCatalogFile("ProDOS", 6, 0x2000, "SHAPES", page).rgba.empty());
    // LDA #$00 is not a Bank Street Writer document; a line of text is.
    std::vector<uint8_t> code(600, 0x60);
    code[0] = 0xa9; code[1] = 0;
    assert(previewCatalogFile("ProDOS", 6, 0, "CODE", code).format != "Bank Street Writer");
    std::vector<uint8_t> letter(40, 'A' | 0x80);
    letter.push_back(0);
    assert(previewCatalogFile("ProDOS", 6, 0, "LETTER", letter).format == "Bank Street Writer");

    // Nested @IF doubles the work at each level: the calculation is bounded.
    std::string sheet = ">A1:";
    for (int i = 0; i < 30; ++i) sheet += "@IF(0=0,";
    sheet += "1";
    for (int i = 0; i < 30; ++i) sheet += ",0)";
    sheet += "\r";
    const auto limited = previewCatalogFile("ProDOS", 4, 0, "SHEET", {sheet.begin(), sheet.end()});
    assert(limited.format != "VisiCalc" || limited.message == "Worksheet calculation limit reached.");

    // An @ in an American document is an @; the French letters are a choice.
    std::vector<uint8_t> mail;
    for (const char c : std::string("WRITE TO JOHN@HOME ABOUT THE [NEW] DISK")) mail.push_back(uint8_t(c | 0x80));
    mail.push_back(0);
    const auto american = previewCatalogFile("ProDOS", 6, 0, "LETTER", mail);
    assert(american.format == "Bank Street Writer" && american.text.find("JOHN@HOME") != std::string::npos &&
           american.text.find("[NEW]") != std::string::npos);
    assert(pom2::previewBytesAs({'{' | 0x80, 't', '{', 13, '@'}, pom2::PreviewInterpretation::FrenchText, 0).text ==
           "\u00e9t\u00e9\n\u00e0");
}

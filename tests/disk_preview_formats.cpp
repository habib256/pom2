// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "diskcommander/DiskFilePreview.h"
#include "diskcommander/AnimationPlayback.h"
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
namespace
{
using Bytes = std::vector<uint8_t>;
void require(bool ok, const std::string& msg)
{
    if (!ok)
        throw std::runtime_error(msg);
}
} // namespace
void checkPreviewFormats(const std::string& dir)
{
    using namespace pom2;
    const auto sample = [&](const std::string& name, unsigned type, unsigned aux) {
        std::ifstream input(dir + "/" + name, std::ios::binary);
        require(bool(input), name);
        Bytes data((std::istreambuf_iterator<char>(input)), {});
        auto p = previewCatalogFile("ProDOS", type, aux, name, data);
        require(p.message.empty(), name + ": " + p.message);
        return p;
    };
    const auto contains = [&](const auto& p, const char* s) {
        require(p.text.find(s) != p.text.npos, p.format + " missing " + s);
    };
    contains(sample("pfs.file", 0x16, 1), "Alice");
    contains(sample("pfs.write", 0x16, 2), "Hello");
    contains(sample("pfs.plan", 0x16, 4), "Jul");
    contains(sample("bank.filer", 6, 0xd3c2), "Hello");
    contains(sample("mouse.write", 0xf1, 0), "Hello");
    contains(sample("multiplan", 0xf4, 0), "R1C1");
    require(sample("fontrix", 6, 0).width > 0, "Fontrix sheet");
    require(sample("sample.pb", 6, 0x4000).width == 280, "Pinball");
    auto movie = sample("movie.mvm", 6, 0x6000);
    require(movie.width == 40 && movie.height == 48 && movie.frameDelayMs.size() == 3, "Movie Maker frames");
    require(movie.frameDelayMs == std::vector<int>({2823, 2823, 2822}), "Movie Maker normal A2FC slideshow delay");
    AnimationPlayback clock;
    const std::vector<int> variable{30, 50, 70};
    clock.update(variable, 0, 1000);
    clock.update(variable, 0, 1195);
    require(clock.frame == 1 && clock.elapsed == 15, "late refresh retains frame phase");
    clock.playing = false;
    clock.update(variable, 0, 2000);
    clock.playing = true;
    clock.update(variable, 0, 2035);
    require(clock.frame == 2 && clock.elapsed == 0, "pause retains remaining time");
    clock.seek(0, 3000);
    clock.update(variable, 2, 3300);
    require(!clock.playing && clock.frame == 2, "finite repeats stop on last frame");
    clock = {};
    clock.update({0, 25, -1}, 0, 100);
    clock.update({0, 25, -1}, 0, 9999);
    require(!clock.playing && clock.frame == 2, "interactive wait survives a late update");
    clock = {};
    const std::vector<int> interactive{25, -1};
    clock.update(interactive, 2, 0);
    clock.update(interactive, 2, 25);
    clock.nextPicture(interactive, 2, 1000);
    require(clock.frame == 0 && clock.playing && clock.completed == 1, "manual advance counts the first pass");
    clock.update(interactive, 2, 1024);
    require(clock.frame == 0, "time spent waiting does not shorten the next frame");
    clock.update(interactive, 2, 1025);
    clock.nextPicture(interactive, 2, 2000);
    require(clock.frame == 1 && !clock.playing && clock.completed == 2, "manual advance finishes the final pass");
    clock = {};
    const std::vector<int> collection{-1, -1};
    clock.update(collection, 0, 0);
    clock.nextPicture(collection, 0, 100);
    require(clock.frame == 1 && !clock.playing, "the next manual picture waits for input");
    clock.nextPicture(collection, 0, 200);
    require(clock.frame == 0 && !clock.playing, "an unlimited collection wraps on request");
    clock = {};
    clock.update({0, 0}, 3, 0);
    require(clock.frame == 1 && !clock.playing && clock.completed == 3, "zero-duration finite repeats finish");
    auto png = sample("colors.png", 6, 0), bmp = sample("colors.bmp", 6, 0),
         jpeg = sample("colors.jpg", 6, 0);
    require(png.width == 3 && png.height == 2 && png.rgba == bmp.rgba && png.rgba.front() == 0xff0000ff &&
                png.rgba.back() == 0xffff8000,
            "PNG/BMP pixels");
    {
        // A chunk before IHDR moves the size the guard reads: an iPhone's CgBI,
        // whose CRC then passed for a height of 250 million.
        std::ifstream input(dir + "/colors.png", std::ios::binary);
        Bytes bytes((std::istreambuf_iterator<char>(input)), {});
        const unsigned char cgbi[] = {0, 0, 0, 4, 'C', 'g', 'B', 'I', 0x50, 0, 0x20, 2, 0x0E, 0xE6, 0xB2, 0x80};
        bytes.insert(bytes.begin() + 8, std::begin(cgbi), std::end(cgbi));
        const auto r = pom2::previewCatalogFile("ProDOS", 6, 0, "IPHONE.PNG", bytes);
        require(r.rgba.empty(), "a PNG whose first chunk is not IHDR is refused");
    }
    require(jpeg.width == 3 && jpeg.height == 2 && jpeg.rgba.size() == 6, "JPEG dimensions");
    auto gif = sample("frames.gif", 6, 0);
    require(gif.frameDelayMs == std::vector<int>{30, 50, 70} && gif.animation.size() == 18 &&
                gif.animation[6] == 0xffff0000 && gif.animation[12] == 0xff00ff00,
            "GIF frames and delays");
    const auto native = [](unsigned type, unsigned aux, const Bytes& data) {
        return previewCatalogFile("ProDOS", type, aux, "TEST", data);
    };
    const std::string worksheet = ">A1:2+3\r";
    Bytes cells(worksheet.begin(), worksheet.end());
    const auto cpmSheet = previewCatalogFile("CPM", 0, 0, "0/budget.vc", cells);
    require(cpmSheet.format == "VisiCalc" && cpmSheet.cells.at({1, 0}).value == "5",
            "VisiCalc worksheet on a volume without ProDOS file types");
    const auto unnamedSheet = native(4, 0, cells);
    require(unnamedSheet.format == "VisiCalc", "worksheet in a TXT file without a suffix");
    for (auto& ch : cells) ch |= 0x80;
    const auto binarySheet = previewCatalogFile("ProDOS", 6, 0, "BUDGET.VC", cells);
    require(binarySheet.format == "VisiCalc", "high-bit worksheet saved as BIN");
    const Bytes quotedText{'>', 'N', 'O', 'T', 'E'};
    const auto quote = native(4, 0, quotedText);
    require(quote.format == "UTF-8" && quote.text == ">NOTE", "ordinary text starting with a quote marker");
    require(previewCatalogFile("CPM", 0, 0, "0/NOTES.VC", quotedText).cells.empty(),
            "a VC suffix alone does not make a worksheet");
    Bytes wordDocument(300);
    wordDocument.insert(wordDocument.end(), {5, 0, 0, 3, 'A', 0x16, 'B', 3, 0, 0, 1, 'C', 255, 255});
    require(native(0x1a, 0, wordDocument).text == "A       B\nC\n", "AppleWorks saved lines and tab stops");
    {
        // [B] FTN $1A: a tab ($16) followed by tab fills ($17) to the stop;
        // each byte one column. Before: every fill jumped a whole stop.
        Bytes filled(300);
        filled.insert(filled.end(), {11, 0, 0, 9, 'A', 0x16, 0x17, 0x17, 0x17, 0x17, 0x17, 0x17, 'B', 255, 255});
        require(native(0x1a, 0, filled).text == "A       B\n", "AppleWorks tab fill is one column");
        // [B] FTN $1A: SFMinVers non-zero → the first two-byte record is
        // invalid. Before: skipped only for 30, so 1 read 0x55 as a length.
        Bytes minVers(300);
        minVers[183] = 1;
        minVers.insert(minVers.end(), {0x55, 0x00, 3, 0, 0, 1, 'C', 255, 255});
        require(native(0x1a, 0, minVers).text == "C\n", "AppleWorks SFMinVers skips the first record");
        // [D] CiderPress II AppleWorks-notes.md @ v1.2.0: AppleWorks 5's
        // MouseText ($C1 → '?') and inverse $81 'A', $E1 'a', $B1 '1'.
        Bytes aw5(300);
        aw5.insert(aw5.end(), {6, 0, 0, 4, 0xc1, 0x81, 0xe1, 0xb1, 255, 255});
        require(native(0x1a, 0, aw5).text == "?Aa1\n", "AppleWorks 5 inverse and MouseText characters");
    }
    {
        // A2FC's reader passes an Epistole high-bit byte on as its low seven
        // bits: $81 must not reach the preview as a control byte.
        const std::string epistole = "_CE hello\x81world\r";
        const auto doc = native(4, 0, Bytes(epistole.begin(), epistole.end()));
        bool clean = true;
        for (const char c : doc.text)
            clean = clean && (static_cast<unsigned char>(c) >= 0x20 || c == '\n' || c == '\t');
        require(doc.format == "Epistole" && clean && doc.text.find("helloworld") != doc.text.npos,
                "word-processor preview carries no control byte");
    }
    std::ifstream gifInput(dir + "/frames.gif", std::ios::binary);
    Bytes finiteGif((std::istreambuf_iterator<char>(gifInput)), {});
    require(finiteGif.size() > 0x50 && finiteGif[0x19] == 0x21 && finiteGif[0x48] == 0x21,
            "GIF fixture extension offsets");
    finiteGif[0x29] = 2; // Two repeats after the first presentation.
    finiteGif.erase(finiteGif.begin() + 0x48, finiteGif.begin() + 0x50); // No delay on picture two.
    auto timedGif = native(6, 0, finiteGif);
    require(timedGif.animationPlays == 3 && timedGif.frameDelayMs == std::vector<int>({30, 0, 70}),
            "GIF loop count and single-use graphic control");
    finiteGif.erase(finiteGif.begin() + 0x19, finiteGif.begin() + 0x2c);
    require(native(6, 0, finiteGif).animationPlays == 1, "GIF without loop extension plays once");
    Bytes screen(32768);
    screen[0] = 0x10;
    screen[0x7d00] = 0x20; // First two dots red, including the fill.
    screen[0x7e02] = 0x00;
    screen[0x7e03] = 0x0f;
    screen[0x7d01] = 0x80;
    screen[0x7e10] = 0xf0; // 640-dot column zero uses palette index 8.
    auto shr = native(0xc1, 0, screen);
    require(shr.width == 640 && shr.height == 200 && shr.rgba[0] == 0xff0000ff && shr.rgba[3] == 0xff0000ff &&
                shr.rgba[640] == 0xff00ff00,
            "VidHD modes, palette and fill");
    // A native screen starts with pixel data, which may spell a host file signature.
    Bytes signatureScreen = screen;
    signatureScreen[0] = 'B';
    signatureScreen[1] = 'M';
    signatureScreen[0x7e09] = 15; // Palette entry 4 (first pixel) is red.
    const auto signatureShr = native(0xc1, 0, signatureScreen);
    require(signatureShr.rgba.size() == 640 * 200 && signatureShr.rgba.front() == 0xff0000ff,
            "raw SHR starting with BM");
    signatureScreen[0] = 0xff;
    signatureScreen[1] = 0xd8;
    signatureScreen[2] = 0xff;
    require(native(0xc1, 0, signatureScreen).rgba.size() == 640 * 200,
            "typed SHR takes precedence over a JPEG signature");
    const Bytes note{'B', 'M', 'P', ' ', 'n', 'o', 't', 'e'};
    require(native(4, 0, note).text == "BMP note", "plain text starting with BM");
    const auto brokenBmp = previewCatalogFile("ProDOS", 6, 0, "TEST.BMP", note);
    require(brokenBmp.format == "BMP" && !brokenBmp.message.empty() && brokenBmp.rgba.empty(),
            "a named BMP with an incomplete header reports an error");
    Bytes animation = screen;
    animation.resize(0x800c);
    animation[0x8004] = 3;
    animation[0x8008] = 12;
    animation.insert(animation.end(), {2, 0x7e, 0xf0, 0, 0, 0, 0, 0});
    auto paint = native(0xc2, 0, animation);
    std::vector<uint32_t> paintPixels;
    const auto* secondPaint = previewFramePixels(paint, 1, paintPixels);
    require(paint.frameDelayMs == std::vector<int>{50, 50} && secondPaint != nullptr &&
                paint.animation.front() == shr.rgba.front() && secondPaint[0] == 0xff00ff00,
            "Paintworks palette delta, frame delimiter and timing");
    Bytes minute = screen;
    minute.resize(0x800c + 4 * 120);
    minute[0x8004] = 1;
    minute[0x8008] = 484 & 255;
    minute[0x8009] = 484 >> 8;
    auto ticks = native(0xc2, 0, minute);
    int ms = 0;
    for (size_t i = 0; i < 120; ++i) ms += ticks.frameDelayMs.at(i);
    require(ticks.frameDelayMs.size() == 121 && ms == 2000 &&
            previewFramePixels(ticks, 120, paintPixels) && paintPixels == shr.rgba,
            "120 Paintworks ticks are two seconds; late frames retain their pixels");
    Bytes dream;
    size_t bits = 0;
    const auto code = [&](unsigned value) {
        for (unsigned j = 0; j < 9; ++j, ++bits) {
            if (bits % 8 == 0)
                dream.push_back(0);
            dream.back() |= ((value >> j) & 1u) << (bits % 8);
        }
    };
    for (size_t i = 0; i < screen.size(); ++i) {
        if (i % 128 == 0)
            code(256);
        code(screen[i]);
    }
    code(257);
    dream.insert(dream.end(), {0, 0, 200, 0, 64, 1, 10, 'D', 'r', 'e', 'a', 'm', 'W', 'o', 'r', 'l', 'd'});
    require(native(0xc0, 0x8005, dream).rgba == shr.rgba, "DreamGrafix literal codes and dictionary resets");
    {
        // [D] CiderPress II SuperHiRes_DreamGrafix.cs:45 @ v1.2.0: a 256-colour
        // stream unpacks to 33 280 bytes. Real LZW strings (9-bit codes, a
        // clear before the table reaches 500) where one string runs across
        // offset 32 768. Before: refused, since the page stopped at 32 768.
        Bytes stream;
        uint32_t seed = 2026;
        const auto rnd = [&] {
            seed = seed * 1103515245u + 12345u;
            return seed >> 16;
        };
        static constexpr uint8_t kValues[] = {0x00, 0x11, 0x22, 0x12, 0x34, 0xff};
        while (stream.size() < 33280) {
            const uint8_t v = kValues[rnd() % 6];
            stream.insert(stream.end(), 1 + rnd() % 12, v);
        }
        stream.resize(33280);
        Bytes lzw;
        uint32_t acc = 0;
        unsigned held = 0, next = 258, straddles = 0;
        const auto put = [&](unsigned value) {
            acc |= value << held;
            for (held += 9; held >= 8; held -= 8, acc >>= 8)
                lzw.push_back(uint8_t(acc));
        };
        std::map<std::string, unsigned> table;
        const auto reset = [&] {
            table.clear();
            for (unsigned i = 0; i < 256; ++i)
                table[std::string(1, char(i))] = i;
            next = 258;
        };
        reset();
        put(256);
        std::string w;
        size_t start = 0;
        const auto emit = [&] {
            put(table.at(w));
            straddles += start < 32768 && start + w.size() > 32768;
        };
        for (size_t i = 0; i < stream.size(); ++i) {
            const std::string wc = w + char(stream[i]);
            if (table.count(wc)) {
                w = wc;
                continue;
            }
            emit();
            if (next < 500)
                table[wc] = next++;
            else {
                put(256);
                reset();
            }
            w = std::string(1, char(stream[i]));
            start = i;
        }
        emit();
        put(257);
        if (held)
            lzw.push_back(uint8_t(acc));
        require(straddles == 1, "the DreamGrafix fixture has a string across offset 32768");
        lzw.insert(lzw.end(), {0, 0, 200, 0, 64, 1, 10, 'D', 'r', 'e', 'a', 'm', 'W', 'o', 'r', 'l', 'd'});
        const auto plainShr = native(0xc1, 0, Bytes(stream.begin(), stream.begin() + 32768));
        const auto dreamShr = native(0xc0, 0x8005, lzw);
        require(!plainShr.rgba.empty() && dreamShr.rgba == plainShr.rgba,
                "DreamGrafix 256-colour stream of 33280 bytes");
    }
    Bytes packed;
    for (size_t i = 0; i < screen.size(); i += 64) {
        packed.push_back(63);
        packed.insert(packed.end(), screen.begin() + i, screen.begin() + i + 64);
    }
    require(native(0xc0, 1, packed).rgba == shr.rgba, "SHR PackBytes");
    packed.pop_back();
    require(native(0xc0, 1, packed).rgba.empty(), "Truncated SHR");
    Bytes apf{0, 0, 0, 0, 4, 'M', 'A', 'I', 'N', 0, 0, 2, 0, 1, 0};
    apf.resize(47);
    apf[18] = 15;
    apf.insert(apf.end(), {1, 0, 2, 0, 0, 0, 0, 0x10});
    apf[0] = apf.size();
    auto pic = native(0xc0, 2, apf);
    require(pic.width == 4 && pic.height == 1 && pic.rgba.front() == 0xff0000ff, "APF row");
    apf.pop_back();
    require(native(0xc0, 2, apf).rgba.empty(), "Truncated APF");
    {
        // [D] CiderPress II SuperHiRes_APF.cs:395-399 @ v1.2.0: five dots in
        // 320 mode take three bytes; a line that unpacks to two repeats its
        // last byte. Before: the picture was refused.
        Bytes odd{0, 0, 0, 0, 4, 'M', 'A', 'I', 'N', 0, 0, 5, 0, 1, 0};
        odd.resize(47);
        odd[18] = 15;
        odd.insert(odd.end(), {1, 0, 3, 0, 0, 0, 1, 0x00, 0x10});
        odd[0] = uint8_t(odd.size());
        const auto oddPic = native(0xc0, 2, odd);
        require(oddPic.width == 10 && oddPic.height == 1 && oddPic.rgba.size() == 10 &&
                    oddPic.rgba[4] == 0xff0000ff && oddPic.rgba[8] == 0xff0000ff && oddPic.rgba[0] != 0xff0000ff,
                "APF line one byte short repeats its last byte");
    }
    auto excluded = native(0xc1, 2, screen);
    require(excluded.rgba.empty() && excluded.animation.empty(), "Brooks outside standard SHR");
    Bytes damaged{4, 0, 10, 0, 'A'};
    require(native(9, 0, damaged).text.empty(), "Truncated Business BASIC");
    // A stored length of 0 may come without the end marker.
    require(!native(9, 0, Bytes{0, 0, 5, 10, 0, 'A', 0}).text.empty(), "Business BASIC without its end marker");
    auto utf = previewBytesAs({'c', 'a', 'f', 0xc3, 0xa9}, PreviewInterpretation::Utf8, 0);
    require(utf.text == "caf\xc3\xa9", "UTF-8");
    const Bytes emoji{0xf0, 0x9f, 0x98, 0x80};
    for (size_t split = 1; split < emoji.size(); ++split) {
        Bytes document{0xc3, 0xa9};
        document.resize(65536 - split, 'x');
        const std::string expected(document.begin(), document.end());
        document.insert(document.end(), emoji.begin(), emoji.end());
        auto automatic = native(4, 0, document);
        require(automatic.format == "UTF-8" && automatic.text == expected, "automatic UTF-8 at preview limit");
        auto manual = previewBytesAs(document, PreviewInterpretation::Utf8, 0);
        require(manual.text == expected && !manual.message.empty(), "manual UTF-8 at preview limit");
        document.back() = '!';
        require(previewBytesAs(document, PreviewInterpretation::Utf8, 0).text.empty(),
                "invalid continuation across the preview limit");
    }
    Bytes invalidTail(65537, 'x');
    invalidTail[65535] = 0xff;
    require(previewBytesAs(invalidTail, PreviewInterpretation::Utf8, 0).message == "Invalid UTF-8.",
            "invalid byte at the preview limit");
    require(previewBytesAs({0x82}, PreviewInterpretation::Cp437, 0).text == "\xc3\xa9", "CP437");
    require(previewBytesAs({0x80}, PreviewInterpretation::Windows1252, 0).text == "\xe2\x82\xac",
            "Windows-1252");
    const auto mask = previewBytesAs({0, 0xf3}, PreviewInterpretation::Mask, 2);
    require(mask.rgba == std::vector<uint32_t>{0xff000000, 0xffffffff}, "sprite opacity mask");
    contains(previewBytesAs({'A', 0, 0, 0, 'B'}, PreviewInterpretation::Records, 4), "0001  B");
}

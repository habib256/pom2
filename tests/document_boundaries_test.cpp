// SPDX-License-Identifier: GPL-3.0-or-later
#include "ApplesoftTokenizer.h"
#include "IntegerBasicListing.h"
#include "basiclisting/BasicListing.h"
#include "diskcommander/ExtendedPreview.h"
#include "diskcommander/PreviewExport.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace {
using namespace pom2;
using Bytes = std::vector<uint8_t>;
int count = 0, failures = 0;

void check(bool ok, const char* name)
{
    if (!ok) ++failures;
    std::printf("%03d %s %s\n", ++count, ok ? "PASS" : "FAIL", name);
}

void word(Bytes& b, unsigned n)
{
    b.push_back(uint8_t(n));
    b.push_back(uint8_t(n >> 8));
}

Bytes sheet(unsigned row, const Bytes& record)
{
    Bytes b(300);
    word(b, unsigned(record.size()) + 2);
    word(b, row);
    b.insert(b.end(), record.begin(), record.end());
    word(b, 65535);
    return b;
}

Bytes number(double value)
{
    uint64_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    Bytes b;
    for (unsigned i = 0; i < 8; ++i) b.push_back(uint8_t(bits >> (8*i)));
    return b;
}

Bytes calculated(const Bytes& formula)
{
    Bytes b(11);
    b[0] = uint8_t(10 + formula.size());
    b[1] = 128;
    b.insert(b.end(), formula.begin(), formula.end());
    b.push_back(255);
    return b;
}

DiskFilePreview preview(unsigned type, const Bytes& b, const std::string& name = "X")
{
    DiskFilePreview p;
    previewClassicDocument(type, name, b, p);
    return p;
}

void spreadsheets()
{
    auto formula = [](const Bytes& tokens, unsigned row = 1) {
        const auto p = preview(27, sheet(row,calculated(tokens)));
        return p.cells.empty() ? std::string{} : p.cells.begin()->second.formula;
    };
    check(formula({0xfe,0,0,0}) == "A1", "reference to current cell");
    check(formula({0xfe,26,0,0}) == "AA1", "column beyond Z");
    check(formula({0xfe,126,0,0}) == "DW1", "last column");
    check(formula({0xfe,127,0,0}) == "#REF", "column too far right");
    check(formula({0xfe,255,0,0}) == "#REF", "negative column");
    check(formula({0xfe,0,255,255}) == "#REF", "row zero reference");
    check(formula({0xfe,1,254,255}) == "#REF", "negative row reference");
    check(formula({0xfe,0,1,0},65535) == "#REF", "reference beyond row word");
    check(formula({0xfe,0,255,255},2) == "A1", "signed relative reference");
    check(formula({0xff,3,'A','"','B'}) == "\"A\"\"B\"", "embedded quote in formula string");
    check(formula({0xff,0}) == "\"\"", "empty string literal");
    check(formula({0xc2,0xf6,0xc3}) == "@Pi+@True", "formula operators");
    Bytes precise = number(1.0000000000000002);
    precise.insert(precise.begin(),0xfd);
    check(formula(precise) == "1.0000000000000002", "formula constant precision");
    auto numeric = [](double x) {
        Bytes b{10,0xa0,0};
        const auto n = number(x);
        b.insert(b.end(), n.begin(), n.end());
        b.push_back(255);
        return worksheetCsv(preview(27, sheet(1,b)),false);
    };
    check(numeric(1234567890123.0) == "1234567890123\r\n", "large integer CSV precision");
    check(numeric(0.1) == "0.1\r\n", "concise decimal");
    auto invalid = [](const Bytes& record) {
        const auto p = preview(27,sheet(1,record));
        return !p.message.empty() && p.cells.empty() && p.text.empty() && !p.worksheetColumns;
    };
    check(invalid(calculated({0xfd,0,0})), "truncated numeric literal");
    check(invalid(calculated({0xff,2,'X'})), "truncated string literal");
    check(invalid(calculated({0xfe,1,2})), "truncated relative reference");
    check(invalid({2,0,'A',129,0}), "partial row discarded");
    check(invalid({254,130,255}), "column skip past right edge");
    check(!invalid({0x80,255}), "zero-column skip is harmless");
    const auto blank = preview(27,sheet(5,{255}));
    check(blank.tableRows == 5, "declared blank final row");
    auto fill = sheet(1,{2,32,0x80,255});
    fill[4] = 3;
    check(worksheetCsv(preview(27,fill),false).find('\0') == std::string::npos, "fill cannot emit NUL");
    fill[306] = 0x8d;
    check(worksheetCsv(preview(27,fill),false) == "???\r\n", "control fill cannot invent lines");
    fill[306] = 0xaa;
    check(worksheetCsv(preview(27,fill),false) == "***\r\n", "high bit printable fill");
}

void documents()
{
    auto database = [](const Bytes& fields) {
        Bytes b(379);
        b[35] = 1;
        b[357] = 1;
        b[358] = 'X';
        word(b,1);
        b.push_back(255);
        word(b,unsigned(fields.size()));
        b.insert(b.end(),fields.begin(),fields.end());
        word(b,65535);
        return preview(25,b);
    };
    auto csv = [&](const Bytes& fields) { return worksheetCsv(database(fields),false); };
    check(csv({1,'A',255}) == "X\r\nA\r\n", "database header");
    check(csv({129,255}) == "X\r\n\r\n", "empty record");
    check(!database({130,255}).message.empty(), "skip beyond field count");
    check(!database({1,'A',129,255}).message.empty(), "skip after last field");
    check(csv({4,0xd4,'X','5','9',255}) == "X\r\n23:59\r\n", "last hour");
    check(csv({6,0xc0,'9','9','L','3','1',255}) == "X\r\n31/12/99\r\n", "last month");
    check(csv({4,'A',13,10,'B',255}) == "X\r\n\"A\nB\"\r\n", "CRLF in field");
    check(csv({4,'A',141,138,'B',255}) == "X\r\n\"A\nB\"\r\n", "high-bit CRLF");
    check(csv({4,'A',13,13,'B',255}) == "X\r\n\"A\n\nB\"\r\n", "two paragraph breaks");
    check(!database({3,'A',255}).message.empty(), "short field");
    const Bytes program{0,0,5,10,0,'X',0};
    check(preview(9,program).text == "10 X\n", "Business BASIC zero length marker");
    check(preview(9,{0,0,5,10,0,255,0}).text.empty(), "truncated extended token");
    check(preview(9,{0,0,5,10,0,127,0}).text == "10 ?\n", "Business BASIC DEL");
    DiskFilePreview reused = database({1,'A',255});
    previewClassicDocument(9,"X",program,reused);
    check(reused.cells.empty() && reused.fieldNames.empty() && reused.text=="10 X\n", "reuse after database");
    reused = preview(26,{});
    previewClassicDocument(9,"X",program,reused);
    check(reused.message.empty(), "reuse after failed document");
}

void exports()
{
    using K = PreviewSaveKind;
    check(previewSaveName("A/B:C",K::Text) == "B_C.txt", "colon in text destination");
    check(previewSaveName("D/PRN",K::Picture) == "_PRN.png", "reserved print device");
    check(previewSaveName("NUL.ext",K::Worksheet) == "_NUL.ext.csv", "reserved device with suffix");
    check(previewSaveName("A<B>C",K::Text) == "A_B_C.txt", "angle brackets");
    check(previewSaveName("A?B*C",K::Text) == "A_B_C.txt", "wildcard destination");
    check(previewSaveName("A|B\"C",K::Text) == "A_B_C.txt", "pipe and quote");
    check(previewSaveName("A\x7f",K::Text) == "A_.txt", "DEL in destination");
    check(previewSaveName("D/",K::Text) == "preview.txt", "empty leaf");
    check(previewSaveName(".",K::Text) == "preview.txt", "dot leaf");
    check(previewSaveName("..",K::Picture) == "preview.png", "parent leaf");
    check(previewSaveName(u8"D/Café",K::Text) == u8"Café.txt", "accented destination");
    DiskFilePreview p;
    p.text = "A";
    p.width = p.height = 1;
    check(previewSaveKind(p,false) == K::Text, "text tab active");
    check(previewSaveKind(p,true) == K::Picture, "picture tab active");
    p.worksheetColumns = 2;
    check(previewSaveKind(p,true) == K::Worksheet, "worksheet takes precedence");
    p.cells[{1,0}] = {"\"A\"","@Pi"};
    p.cells[{2,1}] = {"x\ny",""};
    check(worksheetCsv(p,false) == "\"\"\"A\"\"\",\r\n,\"x\ny\"\r\n", "multiline and doubled quotes");
    check(worksheetCsv(p,true) == "@Pi,\r\n,\"x\ny\"\r\n", "formula and value fallback");
    p.tableRows = 3;
    check(worksheetCsv(p,true) == "@Pi,\r\n,\"x\ny\"\r\n,\r\n", "preserve trailing row");
    const uint32_t pixels[] = {1,2,3,4};
    auto shape = [&](int w, int h, float aspect, int height) {
        std::vector<uint32_t> out{99};
        int actual = -1;
        try { pictureForSaving(pixels,w,h,aspect,out,actual); }
        catch (const std::exception&) { return false; }
        if (height == 0) return out.empty() && actual == 0;
        if (actual != height || out.size() != size_t(w*height)) return false;
        for (int i = 0; i < w*height; ++i)
            if (out[i] != pixels[(i/w)*h/height*w+i%w]) return false;
        return true;
    };
    check(shape(2,2,1,2), "square pixels");
    check(shape(2,2,0.5f,4), "double each row");
    check(shape(2,2,0.01f,16), "vertical repeat cap");
    check(shape(2,2,std::numeric_limits<float>::min(),16), "tiny positive aspect");
    check(shape(2,2,std::numeric_limits<float>::quiet_NaN(),2), "unknown aspect");
    check(shape(0,2,1,0), "zero width clears height");
    check(shape(-1,2,1,0), "negative width");
    check(shape(2,-1,1,0), "negative height");
}

void applesoftCases()
{
    using namespace applesoft;
    auto warnings = [](Bytes body) {
        Bytes p{1,8,42,0};
        p.insert(p.end(),body.begin(),body.end());
        p.insert(p.end(),{0,0,0});
        ListReport report;
        list(0,[&](uint16_t a){ return p.at(a); },p.size(),&report);
        return report.firstLine == (report.untypable ? 42 : -1) ? report.untypable : -1;
    };
    check(warnings({'a'}) == 1, "raw lowercase folds");
    check(warnings({'{','|','}','~'}) == 4, "folded punctuation");
    check(warnings({'?'}) == 1, "raw PRINT abbreviation");
    check(warnings({'X',' ','Y'}) == 1, "raw blank removed");
    check(warnings({'X','\t','Y'}) == 1, "raw tab removed");
    check(warnings({'X','=','Y'}) == 1, "literal equality becomes token");
    check(warnings({'X','+','Y','-','Z'}) == 2, "literal arithmetic operators");
    check(warnings({'&'}) == 1, "literal ampersand");
    check(warnings({0xba,'"','a','?','+','"'}) == 0, "string remains literal");
    check(warnings({0xb2,' ','x','?','~'}) == 0, "comment remains literal");
    check(warnings({0x83,' ', 'x',':','x'}) == 1, "DATA ends at colon");
    check(warnings({0x83,'"',':','"','?',' '}) == 0, "quoted colon in DATA");
    check(warnings({0xba,'"',4,'"'}) == 0, "DOS control byte");
    check(warnings({0xba,'"',10,13,'"'}) == 2, "line breaks inside string");
    check(warnings({0xea,0xeb,0xff}) == 2, "last token and unknown bytes");
    auto roundTrip = [](const std::string& source) {
        Bytes first, second;
        std::vector<TokenizeError> errors;
        if (!tokenize(source,first,errors)) return false;
        ListReport report;
        const auto text = list(0x801,[&](uint16_t a){return first.at(a-0x801);},first.size(),&report);
        return !report.untypable && tokenize(text,second,errors) && first == second;
    };
    check(roundTrip("10 FOR I=ATO3:PRINT I:NEXT"), "A TO ambiguity");
    check(roundTrip("10 DATA a?,\"abc:xyz\":?X"), "mixed DATA and PRINT");
    check(roundTrip("10 REM  a\tb   "), "trailing comment whitespace");
    check(roundTrip("10 PRINT\"hi\x7f\""), "literal DEL");
    check(roundTrip("10 X=ATN(0):HLIN 1,2 AT N"), "ATN and AT");
    check(roundTrip("1 ?1\r2 ?2\r\n1\n3 END"), "replacement and deletion");
    check(roundTrip("63999 END\n0 HOME"), "line number limits");
    check(roundTrip("10 ?\"unterminated  "), "open literal trailing spaces");
    check(roundTrip("10 &FOO:END"), "tokenized ampersand");
    check(roundTrip("10 X=2~3:IF X<>Y THEN 10"), "folded exponent and comparison");
}

void ramCases()
{
    std::array<uint8_t,65536> ram{};
    const auto peek = [&](uint16_t at) { return ram[at]; };
    ram[0xcb]=0x20;
    ram[0x4d]=0x20;
    ram[0x4c]=5;
    const Bytes integer{5,10,0,0x61,1};
    std::copy(integer.begin(),integer.end(),ram.begin()+0x2000);
    auto read = [&](const Bytes& b) {
        ram[0x67]=1; ram[0x68]=8;
        ram[0x69]=uint8_t(1+b.size()); ram[0x6a]=8;
        std::copy(b.begin(),b.end(),ram.begin()+0x801);
        return readBasicListing(peek);
    };
    check(read({}).text == "10 PRINT\n", "Integer BASIC alone");
    check(read({0,0}).text == "10 PRINT\n", "empty Applesoft fallback");
    check(read({7,8,20,0,0x80,0,0,0}).text == "20 END\n", "complete Applesoft wins");
    check(read({7,8,20,0}).text == "10 PRINT\n", "truncated Applesoft header");
    check(read({7,8,20,0,0x80}).text == "10 PRINT\n", "missing line terminator");
    check(read({7,8,20,0,0x80,0}).text == "10 PRINT\n", "missing final link");
    check(read({7,8,20,0,0x80,0,0}).text == "10 PRINT\n", "partial final link");
    const auto fallback = read({7,8,20,0,0xff});
    check(fallback.text == "10 PRINT\n" && fallback.report.untypable == 0, "no stale warning on fallback");
    ram[0x2004]=0;
    check(read({7,8,20,0,0x80}).text.empty(), "neither candidate complete");
    check(integerbasic::list(0x2000,peek,5).empty(), "Integer line without terminator");
}
} // namespace

int main()
{
    spreadsheets();
    documents();
    exports();
    applesoftCases();
    ramCases();
    std::printf("%d cases, %d failures\n",count,failures);
    return failures || count != 100;
}

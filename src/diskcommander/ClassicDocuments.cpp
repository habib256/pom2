// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "ExtendedPreview.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>
#include <limits>

namespace pom2
{
namespace
{
#include "../../third_party/a2fc-readers/BusinessBasicTokens.h"
using Bytes = std::vector<uint8_t>;
// What one preview shows at most: the text is laid out every frame.
constexpr size_t kMaxText = 1024 * 1024, kMaxCells = 65536;
unsigned word(const Bytes& b, size_t at)
{
    return b[at] | (unsigned(b[at + 1]) << 8);
}
std::string plain(const Bytes& b, size_t at, size_t length)
{
    std::string s;
    for (size_t i = 0; i < length; ++i) {
        auto c = b[at + i] & 127;
        if (c == 13 || c == 10) {
            if (c == 13 && i + 1 < length && (b[at + i + 1] & 127) == 10) ++i;
            s += '\n';
        }
        else if (c == 9 || (c >= 32 && c < 127))
            s += char(c);
    }
    return s;
}
bool business(const Bytes& b, std::string& text)
{
    if (b.size() < 3)
        return false;
    size_t at = 2;
    while (at < b.size() && b[at]) {
        if (text.size() > kMaxText)
            return true;
        size_t n = b[at];
        if (n < 4 || n > b.size() - at || b[at + n - 1])
            return false;
        text += std::to_string(word(b, at + 1)) + ' ';
        for (size_t i = at + 3; i < at + n - 1; ++i) {
            unsigned c = b[i];
            if (c < 128) {
                text += c >= 32 && c < 127 ? char(c) : '?';
                continue;
            }
            const char* tok = tokens[c - 128];
            if (c == 255) {
                if (++i >= at + n - 1)
                    return false;
                unsigned id = b[i] & 127;
                tok = id < std::size(extended) ? extended[id] : "";
            }
            text += ' ';
            text += *tok ? tok : "?";
            text += ' ';
        }
        text += '\n';
        at += n;
    }
    // [D] CiderPress II BASIC-notes.md @ 3134148d: "Some files have a stored
    // file length of zero, and may omit the end-of-file marker."
    return at < b.size() || word(b, 0) == 0;
}
bool awp(const Bytes& b, std::string& text)
{
    if (b.size() < 302)
        return false;
    // [B] Apple II File Type Note $1A (Developer CD 1993 PDF): "If SFMinVers
    // [+183] is non-zero, the first line record (two bytes long) is invalid
    // and should be skipped" — any non-zero value, not only 30.
    for (size_t at = 300 + (b[183] ? 2 : 0); at + 2 <= b.size();) {
        if (text.size() > kMaxText)
            return true;
        unsigned n = b[at++], kind = b[at++];
        if (kind == 255 && n == 255)
            return true;
        if (kind >= 0xd0) {
            if (kind == 0xd0)
                text += '\n';
            continue;
        }
        if (n < 2 || n > b.size() - at)
            return false;
        if (b[at] != 255) {
            unsigned count = b[at + 1] & 127;
            if (count > n - 2)
                return false;
            const size_t lineStart = text.size();
            // [B] FTN $1A (Developer CD 1993 File Type Notes PDF p. 24, page
            // image): "$16 Tab character; $17 Tab fill character (used in
            // formatting lines)". [D] CiderPress reformat/AppleWorks.cpp:434-437
            // @ 8f9ebfdc and CiderPress II FileConv/Doc/AppleWorksWP.cs:428-430
            // @ v1.2.0: a fill is ONE space. So a $16 followed by fills is one
            // column (the fills carry the rest of the way to the stop); a
            // lone $16 still jumps to the next 8-column stop.
            for (unsigned i = 0; i < count; ++i) {
                unsigned c = b[at + 2 + i];
                if (c == 0x16 && !(i + 1 < count && b[at + 3 + i] == 0x17))
                    text.append(8 - (text.size() - lineStart) % 8, ' ');
                else if (c == 0x16 || c == 0x17 || c == 0x0b)
                    text += ' ';
                else if (c >= 0xc0 && c <= 0xdf)
                    text += '?'; // MouseText: a glyph, no letter (as TextScreenCapture.h)
                else {
                    // [D] CiderPress II FileConv/Doc/AppleWorks-notes.md "Post-v3
                    // Changes" @ v1.2.0: AppleWorks 5 stores inverse text as
                    // $80-9F (upper case, $40-5F), $A0-BF ($20-3F) and $E0-FF
                    // ($60-7F); shown here as plain text.
                    if (c >= 0x80)
                        c = c >= 0xa0 ? c & 0x7f : c ^ 0xc0;
                    if (c >= 32 && c < 127)
                        text += char(c);
                }
            }
            text += '\n'; // Preserve each stored display line, as in A2FC's AWP viewer.
        }
        at += n;
    }
    return false;
}
// [B] Apple II File Type Note $19 (July 1990): names at +357, 22 bytes each;
// reports of 600 bytes, counted at +38; the first data record is the standard values.
bool database(const Bytes& b, DiskFilePreview& out)
{
    if (b.size() < 381 || !b[35] || b[35] > 30)
        return false;
    auto& names = out.fieldNames;
    auto& text = out.text;
    out.worksheetColumns = b[35];
    size_t at = 357;
    for (unsigned i = 0; i < b[35]; ++i, at += 22) {
        if (at + 22 > b.size() || b[at] > 20)
            return false;
        names.push_back(plain(b, at + 1, b[at]));
    }
    at += 600 * b[38];
    for (unsigned rec = 0; at + 2 <= b.size(); ++rec) {
        unsigned n = word(b, at);
        at += 2;
        if (n == 65535)
            return true;
        if (!n || n > b.size() - at)
            return false;
        size_t end = at + n;
        if (rec) {
            out.tableRows = rec;
            text += "Record " + std::to_string(rec) + "\n";
            for (unsigned col = 0; at < end;) {
                unsigned c = b[at++];
                if (c == 255)
                    break;
                if (c >= 129 && c <= 158) {
                    col += c - 128;
                    if (col > names.size()) return false;
                    continue;
                }
                if (!c || c > 127 || c > end - at || col >= names.size())
                    return false;
                std::string value = plain(b, at, c);
                if (c == 6 && b[at] == 0xc0 && b[at + 3] >= 'A' && b[at + 3] <= 'L')
                    value = plain(b, at + 4, 2) + "/" + std::to_string(b[at + 3] - 'A' + 1) + "/" +
                            plain(b, at + 1, 2);
                else if (c == 4 && b[at] == 0xd4 && b[at + 1] >= 'A' && b[at + 1] <= 'X')
                    value = std::to_string(b[at + 1] - 'A') + ":" + plain(b, at + 2, 2);
                out.cells[{rec, col}] = {value, {}};
                text += names[col++] + ": " + value + '\n';
                at += c;
            }
            text += '\n';
        }
        if (text.size() > kMaxText || out.cells.size() > kMaxCells)
            return true;
        at = end;
    }
    return false;
}
std::string column(unsigned x)
{
    std::string s;
    for (++x; x; x = (x - 1) / 26)
        s.insert(s.begin(), char('A' + (x - 1) % 26));
    return s;
}
std::string storedDouble(const Bytes& b, size_t at)
{
    uint64_t bits = 0;
    for (int i = 7; i >= 0; --i)
        bits = (bits << 8) | b[at + i];
    double d;
    std::memcpy(&d, &bits, sizeof d);
    // Keep the familiar display precision when it round-trips. The same
    // spelling becomes the value or formula constant in an exported CSV.
    for (int digits = 12;; ++digits) {
        std::ostringstream s;
        s.imbue(std::locale::classic());
        s.precision(digits);
        s << d;
        const auto text = s.str();
        if (digits == std::numeric_limits<double>::max_digits10 || !std::isfinite(d)) return text;
        std::istringstream read(text);
        read.imbue(std::locale::classic());
        double back;
        if (read >> back && back == d) return text;
    }
}
// [B] Apple II File Type Note $1B, "Value Formulas": tokens $C0-$FF.
bool formula(const Bytes& b, size_t at, size_t end, unsigned col, unsigned row, std::string& out)
{
    static constexpr const char* names[] = {
        "@Deg",    "@Rad",   "@Pi",    "@True", "@False", "@Not",   "@IsBlank", "@IsNA",  "@IsError", "@Exp",
        "@Ln",     "@Log",   "@Cos",   "@Sin",  "@Tan",   "@ACos",  "@ASin",    "@ATan2", "@ATan",    "@Mod",
        "@FV",     "@PV",    "@PMT",   "@Term", "@Rate",  "@Round", "@Or",      "@And",   "@Sum",     "@Avg",
        "@Choose", "@Count", "@Error", "@IRR",  "@If",    "@Int",   "@Lookup",  "@Max",   "@Min",     "@NA",
        "@NPV",    "@Sqrt",  "@Abs",   "",      "<>",     ">=",     "<=",       "=",      ">",        "<",
        ",",       "^",      ")",      "-",     "+",      "/",      "*",        "(",      "-",        "+",
        "...",     "",       "",       "",
    };
    while (at < end) {
        unsigned t = b[at++];
        if (t < 192)
            continue;
        out += names[t - 192];
        if (t == 0xe0 || t == 0xe7) {
            if (end - at < 3)
                return false;
            at += 3;
        }
        if (t == 0xfd) {
            if (end - at < 8)
                return false;
            out += storedDouble(b, at);
            at += 8;
        }
        if (t == 0xfe) {
            if (end - at < 3)
                return false;
            int dc = static_cast<int8_t>(b[at]), dr = static_cast<int16_t>(word(b, at + 1));
            int c = int(col) + dc;
            const int r = int(row) + dr;
            out += c >= 0 && c < 127 && r >= 1 && r <= 65535
                ? column(unsigned(c)) + std::to_string(r) : "#REF";
            at += 3;
        }
        if (t == 0xff) {
            if (at == end)
                return false;
            unsigned length = b[at++];
            if (length > end - at)
                return false;
            out += '"';
            for (char c : plain(b, at, length)) {
                if (c == '"') out += '"';
                out += c;
            }
            out += '"';
            at += length;
        }
    }
    return true;
}
// [B] Apple II File Type Note $1B: rows start at +300, +302 when +242 is not zero.
bool spreadsheet(const Bytes& b, DiskFilePreview& out)
{
    if (b.size() < 302)
        return false;
    for (size_t at = b[242] ? 302 : 300; at + 2 <= b.size();) {
        if (out.text.size() > kMaxText || out.cells.size() > kMaxCells)
            return true;
        size_t n = word(b, at);
        at += 2;
        if (n == 65535)
            return true;
        if (n < 2 || n > b.size() - at)
            return false;
        size_t end = at + n;
        unsigned row = word(b, at), col = 0;
        out.tableRows = std::max(out.tableRows, row);
        at += 2;
        while (at < end) {
            unsigned len = b[at++];
            if (len == 255)
                break;
            if (len >= 128) {
                col += len - 128;
                if (col > 127) return false;
                continue;
            }
            if (!len || len > end - at || col >= 127)
                return false;
            unsigned f = b[at];
            std::string expr;
            std::string v;
            if (f & 128) {
                if (!(f & 32) && len >= 3 && (b[at + 1] & 8)) {
                    if (b[at + 2] > len - 3)
                        return false;
                    v = plain(b, at + 3, b[at + 2]);
                } else {
                    if (len < 10)
                        return false;
                    v = storedDouble(b, at + 2);
                }
                if (!(f & 32)) {
                    size_t start = (b[at + 1] & 8) ? at + 3 + b[at + 2] : at + 10;
                    if (!formula(b, start, at + len, col, row, expr))
                        return false;
                }
            } else if (f & 32) {
                if (len < 2)
                    return false;
                const unsigned fill = b[at + 1] & 127;
                v.assign(std::min<unsigned>(b[4 + col], 79), fill >= 32 && fill < 127 ? char(fill) : '?');
            } else
                v = plain(b, at + 1, len - 1);
            out.cells[{row, col}] = {v, expr, (f & 128) != 0 && !(len >= 3 && (b[at + 1] & 8) && !(f & 32))};
            out.worksheetColumns = std::max(out.worksheetColumns, col + 1);
            out.text += column(col++) + std::to_string(row) + " = " + (expr.empty() ? v : expr + "  =  " + v) + '\n';
            at += len;
        }
        at = end;
    }
    return false;
}
} // namespace
bool previewClassicDocument(unsigned type, const std::string& name, const Bytes& b, DiskFilePreview& result)
{
    DiskFilePreview out;
    bool good = false;
    if (type == 9 || (name.size() > 4 && name.compare(name.size() - 4, 4, ".BA3") == 0)) {
        out.format = "Apple /// Business BASIC";
        good = business(b, out.text);
    } else if (type == 0x1a) {
        out.format = "AppleWorks Word Processor";
        good = awp(b, out.text);
    } else if (type == 0x19) {
        out.format = "AppleWorks Database";
        good = database(b, out);
    } else if (type == 0x1b) {
        out.format = "AppleWorks Spreadsheet";
        good = spreadsheet(b, out);
    } else
        return false;
    if (!good) {
        out.text.clear();
        out.cells.clear();
        out.worksheetColumns = 0;
        out.tableRows = 0;
        out.fieldNames.clear();
        out.message = "Invalid or incomplete document.";
    } else if (out.text.size() > kMaxText || out.cells.size() > kMaxCells)
        out.message = "Showing the first part of a very long document.";
    result = std::move(out);
    return true;
}
} // namespace pom2

// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "ExtendedPreview.h"
#include <algorithm>
#include <cmath>
#include <charconv>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include "../../third_party/casso-visicalc/Evaluator.inc"

namespace pom2
{
static std::string displayNumber(double number, char format, unsigned width)
{
    const unsigned limit = width - 1;
    if (format == '*' && std::isfinite(number))
        return std::string(static_cast<size_t>(std::clamp(number, 0., double(limit))), '*');
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    if (format == '$' || format == 'I') {
        stream << std::fixed << std::setprecision(format == '$' ? 2 : 0)
               << (format == 'I' ? std::round(number) : number);
    } else {
        for (int precision = std::min(11u, width); precision > 0; --precision) {
            stream.str({});
            stream << std::setprecision(precision) << number;
            if (stream.str().size() <= limit)
                break;
        }
    }
    const auto value = stream.str();
    return value.size() <= limit ? value : std::string(limit, '>');
}

bool previewVisiCalc(const std::vector<uint8_t>& b, DiskFilePreview& out)
{
    if (b.empty() || b.size() > 65535)
        return false;
    VisiCalcSheet::Sheet sheet;
    std::vector<std::string> coordinates;
    std::string source;
    for (auto byte : b) {
        char c = byte & 127;
        if (!c || c == 26)
            break;
        source += c;
    }
    for (size_t at = 0; at < source.size();) {
        auto end = source.find_first_of("\r\n", at);
        std::string line = source.substr(at, end == source.npos ? end : end - at);
        at = end == source.npos ? source.size() : end + 1;
        if (line.empty())
            continue;
        if (line[0] == '/') {
            if (line.rfind("/GO", 0) == 0 && line.size() > 3)
                sheet.byColumns = line[3] != 'R';
            else if (line.rfind("/GF", 0) == 0 && line.size() > 3)
                sheet.format = line[3];
            else if (line.rfind("/GC", 0) == 0 && line.size() > 3) {
                unsigned width = 0;
                if (std::from_chars(line.data() + 3, line.data() + line.size(), width).ec == std::errc{} && width)
                    sheet.columnWidth = std::clamp(width, 2u, 127u);
            }
            continue;
        }
        size_t col, row, n;
        if (line[0] != '>' ||
            !VisiCalcSheet::ParseCoordinate(std::string_view(line).substr(1), col, row, n) ||
            n + 1 >= line.size() || line[n + 1] != ':')
            return false;
        std::string body = line.substr(n + 2);
        if (!body.empty() && body[0] == '/' && body.rfind("/F", 0) != 0 && body.rfind("/-", 0) != 0)
            continue;
        VisiCalcSheet::Cell c;
        c.column = col;
        c.row = row;
        while (body.size() >= 3 && body.rfind("/F", 0) == 0) {
            c.format = body[2];
            body.erase(0, 3);
        }
        if (!body.empty() && body.front() == '"') {
            c.label = true;
            body.erase(0, 1);
        } else if (body.rfind("/-", 0) == 0) {
            c.repeat = true;
            body.erase(0, 2);
        } else if (!body.empty() && body[0] >= 'A' && body[0] <= 'Z')
            c.label = true;
        if (body.size() > 255 || sheet.cells.size() >= 4096)
            return false;
        c.contents = std::move(body);
        sheet.cells.push_back(std::move(c));
        coordinates.push_back(line.substr(1, n));
    }
    if (sheet.cells.empty())
        return false;
    out.format = "VisiCalc";
    try {
        auto values = VisiCalcEvaluator::Evaluate(sheet);
        for (size_t i = 0; i < values.size(); ++i) {
            auto& cell = sheet.cells[i];
            auto& v = values[i];
            out.text += coordinates[i] + "  " + cell.contents;
            char format = cell.format && cell.format != 'D' ? cell.format : sheet.format;
            WorksheetCell entry{cell.contents, {}, cell.label ? format == 'R' : format != 'L' && format != '*'};
            if (cell.repeat && !cell.contents.empty()) {
                entry.value.clear();
                while (entry.value.size() < sheet.columnWidth)
                    entry.value += cell.contents;
                entry.value.resize(sheet.columnWidth);
                entry.alignRight = false;
            }
            if (!cell.label && !cell.repeat && !cell.contents.empty()) {
                out.text += "  =  ";
                using Kind = VisiCalcSheet::Value::Kind;
                if (v.kind == Kind::Number) {
                    std::ostringstream s;
                    s.imbue(std::locale::classic());
                    s.precision(12);
                    s << v.number;
                    entry.value = s.str();
                } else
                    entry.value = v.kind == Kind::Boolean        ? (v.number ? "TRUE" : "FALSE")
                                : v.kind == Kind::NotAvailable ? "NA"
                                                               : "ERROR";
                entry.formula = cell.contents;
                out.text += entry.value;
                if (v.kind == Kind::Number)
                    entry.value = displayNumber(v.number, format, unsigned(sheet.columnWidth));
            }
            out.cells[{unsigned(cell.row), unsigned(cell.column)}] = std::move(entry);
            out.tableRows = std::max(out.tableRows, unsigned(cell.row));
            out.worksheetColumns = std::max(out.worksheetColumns, unsigned(cell.column + 1));
            out.text += '\n';
        }
    } catch (const std::length_error&) {
        out.message = "Worksheet calculation limit reached.";
        out.text = source;
    }
    return true;
}
} // namespace pom2

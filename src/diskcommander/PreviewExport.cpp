// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "PreviewExport.h"
#include "GuestNameText.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace pom2
{

PreviewSaveKind previewSaveKind(const DiskFilePreview& preview, bool pictureShown)
{
    if (preview.worksheetColumns) return PreviewSaveKind::Worksheet;
    if (pictureShown && preview.width > 0 && preview.height > 0) return PreviewSaveKind::Picture;
    if (!preview.text.empty()) return PreviewSaveKind::Text;
    return PreviewSaveKind::None;
}

std::string previewSaveName(const std::string& guestPath, PreviewSaveKind kind)
{
    const auto slash = guestPath.find_last_of('/');
    std::string leaf = slash == std::string::npos ? guestPath : guestPath.substr(slash + 1);
    for (char& c : leaf)
        if (c == '\\' || c == ':' || c == '/' || static_cast<unsigned char>(c) < ' ') c = '_';
    if (leaf.empty() || leaf == "." || leaf == "..") leaf = "preview";
    leaf = hostSafeLeafName(leaf);
    switch (kind) {
    case PreviewSaveKind::Picture: return leaf + ".png";
    case PreviewSaveKind::Worksheet: return leaf + ".csv";
    case PreviewSaveKind::Text: return leaf + ".txt";
    case PreviewSaveKind::None: break;
    }
    return leaf;
}

static void csvField(std::string& out, const std::string& field)
{
    if (field.find_first_of(",\"\r\n") == std::string::npos) {
        out += field;
        return;
    }
    out += '"';
    for (char c : field) {
        if (c == '"') out += '"';
        out += c;
    }
    out += '"';
}

std::string worksheetCsv(const DiskFilePreview& preview, bool formulas)
{
    std::string out;
    const unsigned columns = preview.worksheetColumns;
    if (!columns) return out;
    const bool database = !preview.fieldNames.empty();
    if (database) {
        for (unsigned c = 0; c < columns; ++c) {
            if (c) out += ',';
            csvField(out, c < preview.fieldNames.size() ? preview.fieldNames[c] : std::string());
        }
        out += "\r\n";
    }
    // Rows are one-based (a database's may start at 0, as the grid shows
    // them); a sheet's empty rows stay, so a cell keeps its row.
    const unsigned first = preview.cells.empty() ? 1u : std::min(1u, preview.cells.begin()->first.first);
    const unsigned last = std::max(preview.tableRows,
                                   preview.cells.empty() ? 0u : preview.cells.rbegin()->first.first);
    auto it = preview.cells.begin();
    for (unsigned row = first; row <= last; ++row) {
        while (it != preview.cells.end() && it->first.first < row) ++it;
        for (unsigned c = 0; c < columns; ++c) {
            if (c) out += ',';
            if (it != preview.cells.end() && it->first.first == row && it->first.second == c) {
                const auto& cell = it->second;
                csvField(out, formulas && !cell.formula.empty() ? cell.formula : cell.value);
                ++it;
            }
        }
        while (it != preview.cells.end() && it->first.first == row) ++it;   // past the last column
        out += "\r\n";
    }
    return out;
}

void pictureForSaving(const uint32_t* rgba, int width, int height, float aspect,
                      std::vector<uint32_t>& out, int& outHeight)
{
    out.clear();
    outHeight = 0;
    if (!rgba || width <= 0 || height <= 0) return;
    int repeat = 1;
    if (aspect > 0.f) {
        const double shownHeight = width / double(aspect);
        repeat = int(std::lround(std::clamp(shownHeight / height, 1.0, 8.0)));
    }
    if (height > std::numeric_limits<int>::max() / repeat ||
        size_t(height) * repeat > out.max_size() / size_t(width)) return;
    outHeight = height * repeat;
    out.reserve(size_t(width) * size_t(outHeight));
    for (int y = 0; y < height; ++y)
        for (int r = 0; r < repeat; ++r)
            out.insert(out.end(), rgba + size_t(y) * width, rgba + size_t(y + 1) * width);
}

} // namespace pom2

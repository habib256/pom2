// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "DiskFilePreview.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pom2
{

// What Disk Commander can save a preview as, in a form host programs open:
// a picture as PNG, a document as UTF-8 text, a worksheet or a database as
// CSV. The original bytes stay available through Extract.
enum class PreviewSaveKind { None, Picture, Text, Worksheet };

PreviewSaveKind previewSaveKind(const DiskFilePreview& preview, bool pictureShown);

/// The host file name offered: the guest name, then the extension.
std::string previewSaveName(const std::string& guestPath, PreviewSaveKind kind);

/// RFC 4180 CSV (CRLF lines, fields quoted when they hold a comma, a quote
/// or a line break): a header row of field names for a database, then one
/// row per worksheet row. `formulas` writes a cell's formula, as the program
/// stored it (VisiCalc's @SUM, say), where it has one.
std::string worksheetCsv(const DiskFilePreview& preview, bool formulas);

/// The picture at the shape it is shown: its rows repeated a whole number of
/// times when its pixels are not square (a double hi-res page is 560 x 192
/// dots shown at 280:192, saved 560 x 384; an HGR page is saved as drawn,
/// 280 x 192), so the PNG is not squashed. Never resampled.
void pictureForSaving(const uint32_t* rgba, int width, int height, float aspect,
                      std::vector<uint32_t>& out, int& outHeight);

} // namespace pom2

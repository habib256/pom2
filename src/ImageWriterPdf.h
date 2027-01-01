// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// ImageWriterPdf — multi-page PDF export of ImageWriter sheets.
//
// A stack of `ImageWriter::Page` rasters becomes one self-contained PDF, one
// PDF page per sheet, each at its true physical size (`w/dpi` x `h/dpi`
// inches → PDF points). PDF, not the PostScript of the reference
// implementation (greg-kennedy/ImageWriter): few modern hosts open a bare .ps.
//
// Encoding: each sheet is an 8-bit /Indexed /DeviceRGB image, which the
// raster already is (one byte per pixel in the `yyyxxxxx` ribbon/intensity
// encoding, palette from `ImageWriter::indexToRgb`), compressed for
// /FlateDecode by stb's `stbi_zlib_compress`: no new dependency, ~6x smaller
// than the equivalent RGB and ~30x smaller than uncompressed.

#ifndef POM2_IMAGEWRITER_PDF_H
#define POM2_IMAGEWRITER_PDF_H

#include "ImageWriter.h"

#include <string>
#include <vector>

namespace pom2 {

/// Write `pages` (in order, one PDF page each) to `path`. Parent
/// directories are created. Returns false and fills `err` on failure;
/// an empty `pages` is an error (a zero-page PDF is malformed).
/// Pointers must be non-null and outlive the call.
bool writeImageWriterPdf(const std::vector<const ImageWriter::Page*>& pages,
                         const std::string& path, std::string& err);

} // namespace pom2

#endif // POM2_IMAGEWRITER_PDF_H

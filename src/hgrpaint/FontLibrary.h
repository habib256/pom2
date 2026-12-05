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

// FontLibrary — where the Paint editor's Text tool finds its fonts: which
// file names are fonts, the font remembered with its settings (and the
// recent ones), the folders a system keeps its fonts in, and the search over
// their file names. No ImGui. Everything here is pure except the two
// functions marked as reading the disk (scanFontFolders, peekFontOutline),
// which a test runs against a folder of its own (tests/paint_font_test.cpp).

#ifndef HGRPAINT_FONT_LIBRARY_H
#define HGRPAINT_FONT_LIBRARY_H

#include "PaintFont.h"   // SheetLayout, PaintFont::kDefaultThreshold

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hgrpaint {

// ── File names ────────────────────────────────────────────────────────────

/// A font file by its name: .ttf .ttc .otf .bdf, any case.
bool isFontFileName(const std::string& name);
/// A picture a sheet font is cut from: .png .bmp .gif, any case.
bool isFontPictureName(const std::string& name);

// ── The chosen font and its settings ──────────────────────────────────────

enum class FontSource : std::uint8_t { Builtin = 0, File = 1, AppleII = 2 };

struct FontSettings {
    FontSource source = FontSource::Builtin;
    int px = 16;                                  ///< TrueType em size
    int threshold = PaintFont::kDefaultThreshold; ///< TrueType weight (lower = bolder)
    SheetLayout sheet;                            ///< a picture's cell grid
    std::string path;                             ///< the file (File)
    bool operator==(const FontSettings& o) const
    {
        return source == o.source && px == o.px && threshold == o.threshold &&
               sheet == o.sheet && path == o.path;
    }
};

/// The settings string (setting `hgr_paint_font`, and each line of
/// `hgr_paint_font_recent`): "v2 source px threshold cellW cellH first
/// invert proportional codepage path". Empty for the built-in font.
std::string formatFontSettings(const FontSettings& f);
/// Reads the v2 string and the one before it ("px threshold cellW cellH
/// first invert proportional builtin path", 2026-12-03), whose sheets were
/// read as Latin-1. Values are clamped; false (and `out` untouched) when the
/// string is not one of the two.
bool parseFontSettings(const std::string& s, FontSettings& out);

// ── Recent fonts ──────────────────────────────────────────────────────────

constexpr std::size_t kMaxRecentFonts = 8;
/// `f` first, the same path dropped from further down, at most 8 kept.
/// Only file fonts are remembered (the others are always in the list).
void pushRecentFont(std::vector<FontSettings>& list, const FontSettings& f);
/// `path` out of the list.
void dropRecentFont(std::vector<FontSettings>& list, const std::string& path);
/// One settings string a line.
std::string formatRecentFonts(const std::vector<FontSettings>& list);
std::vector<FontSettings> parseRecentFonts(const std::string& s);

// ── The system's font folders ─────────────────────────────────────────────

enum class FontPlatform : std::uint8_t { None, MacOS, Windows, Linux };

struct FontFolder {
    std::string path;
    bool user = false;        ///< the user's own fonts (shown "Your fonts")
    bool recursive = false;   ///< fonts sit in sub-folders (Linux)
    bool operator==(const FontFolder& o) const
    {
        return path == o.path && user == o.user && recursive == o.recursive;
    }
};

/// Where `platform` keeps fonts. `home` / `localAppData` / `winDir` are the
/// user's home, %LOCALAPPDATA% and %WINDIR% (empty: that folder is skipped).
///   macOS:   ~/Library/Fonts, /Library/Fonts, /System/Library/Fonts,
///            /System/Library/Fonts/Supplemental
///   Windows: %LOCALAPPDATA%\Microsoft\Windows\Fonts, %WINDIR%\Fonts
///   Linux:   ~/.local/share/fonts, ~/.fonts, /usr/local/share/fonts,
///            /usr/share/fonts (all recursive)
std::vector<FontFolder> fontFolderCandidates(FontPlatform platform, const std::string& home,
                                             const std::string& localAppData,
                                             const std::string& winDir);
/// This build's platform (None in the browser: it has no system fonts).
FontPlatform hostFontPlatform();
/// fontFolderCandidates for this machine, from its environment
/// (pom2::envPath). Empty in the browser.
std::vector<FontFolder> hostFontFolders();

// ── The search ────────────────────────────────────────────────────────────

struct FontFileEntry {
    std::string path;      ///< UTF-8
    std::string display;   ///< fontDisplayName of the file name
    bool user = false;     ///< from a "Your fonts" folder
};

/// The name shown for a font file: no extension, '-' and '_' as spaces.
std::string fontDisplayName(const std::string& fileName);
/// Every word of `query` (split on spaces) is in `display`, case ignored.
/// An empty query matches everything.
bool fontNameMatches(const std::string& display, const std::string& query);
/// Sorted by display name, case ignored; one entry a file name (case
/// ignored: the first folder in the scan's order wins).
void sortFontEntries(std::vector<FontFileEntry>& entries);
/// The indexes of the entries `query` matches, in order.
std::vector<int> filterFontEntries(const std::vector<FontFileEntry>& entries,
                                   const std::string& query);

constexpr std::size_t kMaxFontEntries = 4000;   ///< the scan stops there
constexpr int kMaxFontDepth = 5;                ///< sub-folders below a recursive folder

/// READS THE DISK: the font files (isFontFileName) in `folders`, file names
/// only — no font is opened. Bounded: kMaxFontEntries files, kMaxFontDepth
/// levels, no symbolic link to a folder followed (so no loop), unreadable
/// folders skipped. `truncated` is set when the bound was reached. Sorted
/// and de-duplicated (sortFontEntries).
std::vector<FontFileEntry> scanFontFolders(const std::vector<FontFolder>& folders,
                                           bool* truncated = nullptr);

enum class FontOutline : std::uint8_t { Unknown, TrueType, PostScript };
/// READS THE DISK, a few bytes: PostScript when the file (or the first font
/// of a collection) starts 'OTTO' — CFF outlines, which TrueTypeFace refuses.
/// Unknown when it cannot be read; TrueType otherwise (a BDF too).
FontOutline peekFontOutline(const std::string& path);

} // namespace hgrpaint

#endif // HGRPAINT_FONT_LIBRARY_H

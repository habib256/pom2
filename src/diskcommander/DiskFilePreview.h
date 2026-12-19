// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <utility>
#include <string>
#include <vector>

namespace pom2
{

struct WorksheetCell {
    std::string value;
    std::string formula;
    bool alignRight = false;
};

struct DiskFilePreview;

/// A preview still being made: a film is drawn by its own 6502 player, more
/// than a second of emulation that a window cannot wait for.
struct PreviewWork {
    virtual ~PreviewWork() = default;
    /// Goes on until `until` or the end. True once `out` is complete.
    virtual bool advance(DiskFilePreview& out, std::chrono::steady_clock::time_point until) = 0;
};

struct DiskFilePreview {
    // One-based row, zero-based column, as in the source spreadsheet readers.
    std::map<std::pair<unsigned, unsigned>, WorksheetCell> cells;
    unsigned worksheetColumns = 0;
    unsigned tableRows = 0;
    std::vector<std::string> fieldNames;
    std::string format;
    std::string text;
    std::string message;
    std::vector<uint32_t> rgba;
    // Animated previews store full composited frames consecutively.
    std::vector<uint32_t> animation;
    // Guest animations keep native 8 KiB HGR pages after the first RGBA picture.
    std::vector<uint8_t> hgrFrames;
    std::vector<uint8_t> shrFrames;
    std::vector<int> frameDelayMs;
    int animationPlays = 0; // 0 loops, positive counts complete presentations.
    float aspect = 0.f;
    int width = 0;
    int height = 0;
    // Set while pictures are still to come (continuePreview).
    std::shared_ptr<PreviewWork> work;
};

/// Goes on with `preview.work` for about `budget`. True while work is left;
/// what comes out does not depend on how it was cut.
bool continuePreview(DiskFilePreview& preview, std::chrono::milliseconds budget);

const uint32_t* previewFramePixels(const DiskFilePreview& preview, size_t frame, std::vector<uint32_t>& scratch);

enum class PreviewInterpretation { Automatic, AppleText, Utf8, Cp437, Windows1252, Records, Sprite, Mask, FrenchText };
DiskFilePreview previewBytesAs(const std::vector<uint8_t>& bytes, PreviewInterpretation mode, int size);

using ReadPreviewSibling = std::function<bool(const std::string&, std::vector<uint8_t>&)>;
/// Complete on return, unless `deferred`: a film then comes back with its
/// `work` to do, and keeps `readSibling` for as long.
DiskFilePreview previewCatalogFile(const std::string& filesystem, uint8_t type, uint16_t aux,
                                   const std::string& path, const std::vector<uint8_t>& bytes,
                                   const ReadPreviewSibling& readSibling = {}, bool deferred = false);

DiskFilePreview previewDiskFile(bool prodos, uint8_t type, uint16_t aux, const std::vector<uint8_t>& bytes);

} // namespace pom2

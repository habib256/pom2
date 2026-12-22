// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "ExtendedPreview.h"
#include "VidHDShrRow.h"

#include "ApplesoftListing.h"
#include "IntegerBasicListing.h"
#include "hgrpaint/HgrConvert.h"
#include "hgrpaint/HgrPaintModel.h"
#include "hgrpaint/HgrPageTag.h"

#include <algorithm>
#include <array>

namespace pom2
{
namespace
{

constexpr std::size_t kPageSize = 8192;
constexpr std::size_t kVisiblePageSize = 8184;
constexpr std::size_t kTextLimit = 64 * 1024;

std::string screenText(const std::string& input, bool dosText, bool showControls = false)
{
    std::string text;
    text.reserve(input.size());
    bool afterCarriageReturn = false;
    for (unsigned char byte : input) {
        if (dosText)
            byte &= 0x7f;
        if (byte == '\r')
            text += '\n';
        else if (byte == '\n') {
            if (!afterCarriageReturn)
                text += '\n';
        } else if (showControls && byte < 32) {
            text += '^';
            text += static_cast<char>('@' + byte);
        } else if (byte == '\t')
            text += '\t';
        else if (byte == 0 && dosText)
            text += ' ';
        else
            text += byte >= 32 && byte < 127 ? static_cast<char>(byte) : '?';
        afterCarriageReturn = byte == '\r';
    }
    return text;
}

bool validApplesoft(const std::vector<uint8_t>& bytes)
{
    // Walk the on-disk lines like ApplesoftListing. DOS links are relative
    // to the load address, which need not be $0801.
    std::size_t at = 0;
    while (at + 2 <= bytes.size()) {
        if (bytes[at] == 0 && bytes[at + 1] == 0)
            // The list ends here whatever follows: most files SAVEd under
            // ProDOS hold one more byte, and some carry machine code ([D]
            // CiderPress II FileConv/Code/Applesoft.cs:154-161 @ v1.2.0
            // (c3ef1359): one extra byte silently, more with a warning).
            return at != 0 || bytes.size() <= 3;
        if (at + 4 >= bytes.size())
            return false;
        const auto end = std::find(bytes.begin() + at + 4, bytes.end(), 0);
        if (end == bytes.end())
            return false;
        at = static_cast<std::size_t>(end - bytes.begin()) + 1;
    }
    return false;
}

// The bytes of `bytes` that are Integer BASIC lines, from the start: code
// appended to a program (Apple's own service disk does) is not listed.
std::size_t integerLines(const std::vector<uint8_t>& bytes)
{
    std::size_t at = 0;
    while (bytes.size() - at >= 4) {
        const std::size_t length = bytes[at];
        if (length < 4 || length > bytes.size() - at || bytes[at + length - 1] != 1)
            break;
        at += length;
    }
    return at;
}

bool unpackPicture(const std::vector<uint8_t>& bytes, std::vector<uint8_t>& page, std::size_t limit)
{
    // [B] Apple IIgs TN #94 (Sept 1990), quoting Toolbox Ref. vol. 1
    // p. 14-39 (not seen): the two high bits pick literal, byte run,
    // four-byte pattern run, or one byte taken as four; flag $FF =
    // 64 × 4 = 256 bytes.
    for (std::size_t i = 0; i < bytes.size();) {
        const uint8_t control = bytes[i++];
        const std::size_t count = (control & 0x3f) + 1;
        const unsigned mode = control >> 6;
        const std::size_t input = mode == 0 ? count : mode == 2 ? 4 : 1;
        const std::size_t output = mode >= 2 ? 4 * count : count;
        if (input > bytes.size() - i || output > limit - page.size())
            return false;
        for (std::size_t j = 0; j < output; ++j)
            page.push_back(bytes[i + j % input]);
        i += input;
    }
    return true;
}

bool pictureSize(std::size_t bytes, bool doubleHires)
{
    if (!doubleHires)
        return bytes >= kVisiblePageSize && bytes <= kPageSize;
    // Both banks may omit all eight final screen-hole bytes. Otherwise
    // require a full first bank and enough bytes to render the second.
    return bytes == 2 * kVisiblePageSize || (bytes >= kPageSize + kVisiblePageSize && bytes <= 2 * kPageSize);
}

void renderPicture(DiskFilePreview& result, const std::vector<uint8_t>& bytes, bool doubleHires)
{
    std::array<uint8_t, 2 * kPageSize> page{};
    std::copy(bytes.begin(), bytes.end(), page.begin());
    result.aspect = 280.f / 192.f;
    result.width = doubleHires ? 560 : 280;
    result.height = 192;
    result.rgba.resize(static_cast<std::size_t>(result.width) * result.height);
    if (!doubleHires) {
        hgrpaint::hgrRenderPageRgb(page.data(), result.rgba.data());
        return;
    }
    const auto bankStride = bytes.size() == 2 * kVisiblePageSize ? kVisiblePageSize : kPageSize;
    for (int y = 0; y < result.height; ++y) {
        const int offset = hgrpaint::hgrByteOffset(0, y);
        hgrpaint::dhgrDecodeScanlineRgb(page.data() + offset, page.data() + bankStride + offset,
                                        result.rgba.data() + y * result.width);
    }
}

} // namespace

DiskFilePreview previewDiskFile(bool prodos, uint8_t type, uint16_t aux, const std::vector<uint8_t>& bytes)
{
    DiskFilePreview result;
    if (type == (prodos ? 0x04 : 0x00)) {
        result.format = "Text";
        const auto end = bytes.begin() + std::min(bytes.size(), kTextLimit);
        result.text = screenText(std::string(bytes.begin(), end), !prodos);
        if (bytes.size() > kTextLimit)
            result.message = "Showing the first 64 KiB.";
        return result;
    }
    const bool applesoft = type == (prodos ? 0xfc : 0x02);
    const bool integerBasic = type == (prodos ? 0xfa : 0x01);
    if (applesoft || integerBasic) {
        result.format = applesoft ? "Applesoft BASIC" : "Integer BASIC";
        const auto peek = [&](uint16_t address) { return bytes[address]; };
        const std::size_t listed = applesoft ? bytes.size() : integerLines(bytes);
        if (bytes.size() >= kTextLimit || !(applesoft ? validApplesoft(bytes) : listed != 0)) {
            result.message = "Invalid or oversized BASIC program.";
            return result;
        }
        applesoft::ListReport report;
        result.text = screenText(applesoft ? applesoft::list(0, peek, bytes.size(), &report)
                                           : integerbasic::list(0, peek, listed),
                                 false, true);
        if (report.untypable)
            result.message = "Some tokens could not be represented verbatim.";
        else if (listed != bytes.size())
            result.message = std::to_string(bytes.size() - listed) + " bytes follow the program.";
        return result;
    }
    const bool photo = prodos && type == 0x08;
    const bool packed = photo && (aux == 0x4000 || aux == 0x4001);
    const bool binary = type == (prodos ? 0x06 : 0x04);
    const bool taggedHgr = binary && hgrpaint::isTaggedHgrPage(bytes);
    // FOT type notes $08/$0000, $08/$4000 and $08/$4001. A BIN
    // additionally needs a matching screen address and length.
    // [B] FTN $08 (aux ≤ $3FFF) and $08/$4001 (File Type Notes PDF p. 11,
    // page image): the auxiliary 8 KB first, then main. The mode byte at
    // +120 is not read: double hi-res is told by length.
    // (previewCatalogFile draws a BIN of screen length, 8184-8199 or
    // 16376-16391 bytes, whatever its address.)
    const bool doubleHires = packed ? aux == 0x4001 : pictureSize(bytes.size(), true);
    const bool screenAddress = aux == 0x2000 || (!doubleHires && aux == 0x4000);
    const bool recognizedType = (photo && aux < 0x4000) || (binary && screenAddress);
    result.format = doubleHires ? "Double Hi-Res" : "Hi-Res";
    if (packed) {
        const auto limit = (doubleHires ? 2 : 1) * kPageSize;
        std::vector<uint8_t> page;
        page.reserve(limit);
        if (unpackPicture(bytes, page, limit) && pictureSize(page.size(), doubleHires))
            renderPicture(result, page, doubleHires);
        else
            result.message = "Invalid packed picture.";
    } else if (taggedHgr || (recognizedType && pictureSize(bytes.size(), doubleHires))) {
        renderPicture(result, bytes, doubleHires);
    } else {
        result.format.clear();
        result.message = "No preview for this file type.";
    }
    return result;
}

static DiskFilePreview detectCatalogFile(const std::string& fs, uint8_t type, uint16_t aux, const std::string& path,
                                         const std::vector<uint8_t>& bytes, const ReadPreviewSibling& readSibling)
{
    std::string name = path.substr(path.find_last_of('/') + 1);
    for (auto& c : name)
        if (c >= 'a' && c <= 'z')
            c -= 32;
    const bool dos = fs == "DOS";
    const unsigned mapped = dos ? (type == 4   ? 6
                                   : type == 0 ? 4
                                   : type == 1 ? 0xfa
                                   : type == 2 ? 0xfc
                                               : 0xff)
                                : type;
    DiskFilePreview result;
    const auto suffix = name.substr(name.find_last_of('.') + 1);
    for (const char* disk : {"DSK", "DO", "PO", "WOZ", "NIB", "2MG", "2IMG", "HDV", "DC", "DC42", "IMD"}) {
        if (mapped != 4 && suffix == disk && name.find_last_of('.') != name.npos) {
            result.message = "Extract this disk image, then open it directly in POM2.";
            return result;
        }
    }
    if ((mapped == 6) && name.size() > 6 && name.compare(name.size() - 6, 5, ".FOTO") == 0 &&
        (name.back() == '1' || name.back() == '2')) {
        auto companion = path;
        companion.back() = name.back() == '1' ? '2' : '1';
        std::vector<uint8_t> other;
        result.format = "Purplesoft GRLOAD";
        if (!readSibling || !readSibling(companion, other))
            result.message = "Missing or unreadable companion: " + companion;
        else
            previewFotoPair(name.back() == '1' ? bytes : other, name.back() == '1' ? other : bytes, result);
        return result;
    }
    const unsigned appleType = fs == "ProDOS" || dos ? mapped : 0xff;
    if (previewAppleScreen(appleType, aux, name, bytes, result) ||
        previewAuthoredPicture(appleType, aux, name, bytes, result) ||
#ifndef DISKCOMMANDER_NO_GUEST_CPU
        previewGuestGraphic(appleType, aux, name, bytes, path, readSibling, result) ||
#endif
        previewGlyphs(appleType, aux, name, bytes, result) ||
        previewGraphic(appleType, aux, name, bytes, result) ||
        previewClassicDocument(appleType, name, bytes, result) ||
        previewLegacyDocument(fs, mapped, aux, name, bytes, result) ||
        previewTextDocument(fs, appleType, aux, name, bytes, result))
        return result;
    if ((dos || fs == "ProDOS") && mapped == 6) {
        size_t n = bytes.size();
        if ((n >= 8184 && n <= 8199) || (n >= 16376 && n <= 16391)) {
            std::vector<uint8_t> page = bytes;
            page.resize(n < 16376 ? 8192 : 16384);
            return previewDiskFile(true, 8, 0, page);
        }
    }
    if (dos || fs == "ProDOS")
        return previewDiskFile(!dos, type, aux, bytes);
    result.message = "No preview for this file type.";
    return result;
}

bool continuePreview(DiskFilePreview& preview, std::chrono::milliseconds budget)
{
    // Held here: the last step drops it from the preview.
    const auto work = preview.work;
    if (work && work->advance(preview, std::chrono::steady_clock::now() + budget))
        preview.work.reset();
    return preview.work != nullptr;
}

DiskFilePreview previewCatalogFile(const std::string& fs, uint8_t type, uint16_t aux, const std::string& path,
                                   const std::vector<uint8_t>& bytes, const ReadPreviewSibling& readSibling,
                                   bool deferred)
{
    auto result = detectCatalogFile(fs, type, aux, path, bytes, readSibling);
    while (!deferred && continuePreview(result, std::chrono::hours(1))) {}
    return result;
}

const uint32_t* previewFramePixels(const DiskFilePreview& preview, size_t frame, std::vector<uint32_t>& scratch)
{
    if (frame >= preview.frameDelayMs.size()) return nullptr;
    if (frame && !preview.hgrFrames.empty()) {
        const size_t offset = (frame - 1) * 8192;
        if (offset + 8192 > preview.hgrFrames.size()) return nullptr;
        scratch.resize(280 * 192);
        hgrpaint::hgrRenderPageRgb(preview.hgrFrames.data() + offset, scratch.data());
        return scratch.data();
    }
    if (frame && !preview.shrFrames.empty()) {
        const size_t offset = (frame - 1) * 32768;
        if (offset + 32768 > preview.shrFrames.size()) return nullptr;
        scratch.resize(640 * 200);
        vidhd::renderShrPage(preview.shrFrames.data() + offset, scratch.data());
        return scratch.data();
    }
    const size_t stride = size_t(preview.width) * preview.height;
    if ((frame + 1) * stride > preview.animation.size()) return nullptr;
    return preview.animation.data() + frame * stride;
}

} // namespace pom2

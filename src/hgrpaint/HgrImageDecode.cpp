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

// Pom1 Apple 1 Emulator
// Copyright (C) 2000-2026 Verhille Arnaud
//
// hgrpaint::decodeImageFile — PNG/JPG/BMP → RGBA via stb_image. Kept in its own
// translation unit so the pure converter (HgrConvert.cpp) stays unit-testable
// without pulling in an image decoder. The stb_image *implementation* is linked
// from the host app (POM1: main_imgui / MainWindow_Dialogs; POM2:
// Pom2HgrPaintHost.cpp, the one non-static STB_IMAGE_IMPLEMENTATION); here we
// only use its declarations.

#include "HgrConvert.h"

// Bare include so the portable hgrpaint/ toolkit doesn't hardcode POM1's tree:
// the host must put stb_image.h on the include path (POM1 adds
// src/third_party/stb in CMakeLists.txt). decl only — impl linked from the app.
#include "stb_image.h"
#include "Utf8Path.h"

#include <filesystem>
#include <memory>

namespace hgrpaint {
namespace {

bool imageDimensionsFit(int w, int h)
{
    return w > 0 && h > 0 && w <= 2048 && h <= 2048 &&
           static_cast<uint64_t>(w) * static_cast<uint64_t>(h) <= 4000000;
}

std::string imageDecodeError()
{
    const char* why = stbi_failure_reason();
    return std::string("cannot decode image: ") + (why ? why : "unknown format");
}

} // namespace

bool decodeImageFile(const std::string& path, int& w, int& h,
                     std::vector<uint8_t>& rgba, std::string& err)
{
    w = h = 0;
    rgba.clear();
    err.clear();
    namespace fs = std::filesystem;
    std::error_code ec;
    constexpr std::uintmax_t kMaxSourceBytes = 64u * 1024u * 1024u;
    const auto fileBytes = fs::file_size(pom2::fsPath(path), ec);
    if (ec || fileBytes > kMaxSourceBytes) {
        err = "image source is not a regular file or exceeds 64 MiB";
        return false;
    }
    // Both operations use the same open stream, with the host's UTF-8 path
    // handling. stb_image rewinds it after reading the header.
    // A deleter of our own, not `decltype(&std::fclose)`: glibc declares
    // fclose with attributes, and GCC refuses to carry them into a template
    // argument (-Werror=ignored-attributes) — Linux CI stopped here.
    struct CloseFile { void operator()(std::FILE* f) const { if (f) std::fclose(f); } };
    const std::unique_ptr<std::FILE, CloseFile> file(pom2::fopenUtf8(path, "rb"));
    if (!file) { err = "cannot open image file"; return false; }
    int width = 0, height = 0, channels = 0;
    if (!stbi_info_from_file(file.get(), &width, &height, &channels)) {
        err = imageDecodeError();
        return false;
    }
    if (!imageDimensionsFit(width, height)) {
        err = "image larger than 2048 pixels a side or 4 megapixels";
        return false;
    }
    const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load_from_file(file.get(), &width, &height, &channels, 4), stbi_image_free);
    if (!pixels) {
        err = imageDecodeError();
        return false;
    }
    if (!imageDimensionsFit(width, height)) {
        err = "image larger than 2048 pixels a side or 4 megapixels";
        return false;
    }
    rgba.assign(pixels.get(), pixels.get() + static_cast<std::size_t>(width) * height * 4);
    w = width;
    h = height;
    return true;
}

} // namespace hgrpaint

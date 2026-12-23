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

#include "MediaDirectoryCache.h"
#include "Utf8Path.h"

#include <algorithm>
#include <filesystem>

namespace pom2 {
namespace {
namespace fs = std::filesystem;
using Listing = MediaDirectoryCache::Listing;
using Names = MediaDirectoryCache::Names;

bool acceptsSonySize(const fs::directory_entry& file, const std::string& ext)
{
    // Bitstream sizes do not identify their payload. Raw and 2IMG images
    // allow up to 4095 bytes of header and metadata around the blocks.
    if (ext == ".woz" || ext == ".moof") return true;
    std::error_code ec;
    const auto size = file.file_size(ec);
    if (ec) return false;
    for (const auto bytes : {409600u, 819200u, 1474560u})
        if (size >= bytes && size < bytes + 4096) return true;
    return false;
}

enum class Scan { Flat, Recursive, Sony };

const Listing& refresh(Listing& cache, double now, Names roots,
                       const std::vector<std::string>& extensions, Scan scan)
{
    if (now >= cache.stamp && now - cache.stamp < MediaDirectoryCache::rescanSeconds)
        return cache;
    cache.stamp = now;
    cache.dir.clear();
    cache.entries.clear();
    for (const char* dir : roots) {
        std::error_code ec;
        const auto root = fsPath(dir);
        if (!fs::is_directory(root, ec)) continue;
        const auto add = [&](const fs::directory_entry& file) {
            std::error_code error;
            if (!file.is_regular_file(error)) return;
            // Any case, as the Disk Library: old archives hold DISK.DSK, and
            // POM2 ships ADTPRO-2.1.0.PO.
            auto ext = utf8(file.path().extension());
            for (char& c : ext) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (extensions.size() && std::find(extensions.begin(), extensions.end(), ext)
                                      == extensions.end()) return;
            if (scan == Scan::Sony && !acceptsSonySize(file, ext)) return;
            cache.entries.push_back({utf8(file.path().lexically_relative(root)), utf8(file.path())});
        };
        // A removable volume can disappear even during iterator increment.
        if (scan == Scan::Flat) {
            for (fs::directory_iterator it(root, ec), end; it != end; it.increment(ec))
                add(*it);
        } else {
            for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec),
                    end; it != end; it.increment(ec)) {
                const auto name = utf8(it->path().filename());
                if (!name.empty() && name.front() == '.') {
                    it.disable_recursion_pending();
                    continue;
                }
                add(*it);
            }
        }
        if (scan == Scan::Sony && cache.entries.empty()) continue;
        cache.dir = dir;
        break;
    }
    std::sort(cache.entries.begin(), cache.entries.end(),
              [](const auto& a, const auto& b) { return a.name < b.name; });
    return cache;
}
} // namespace

const MediaDirectoryCache::Listing& MediaDirectoryCache::listing(
    double now, const std::string& key, Names roots, Names extensions, bool recursive)
{
    return refresh(listings_[key], now, roots, {extensions.begin(), extensions.end()},
                   recursive ? Scan::Recursive : Scan::Flat);
}

const MediaDirectoryCache::Listing& MediaDirectoryCache::images(
    double now, const std::string& key, Names roots, const char* extensionsCsv, bool recursive)
{
    std::vector<std::string> extensions(1, ".");
    for (const char* c = extensionsCsv; *c; ++c) {
        if (*c == ',') extensions.emplace_back(".");
        else extensions.back() += *c;
    }
    return refresh(listings_[key], now, roots, extensions, recursive ? Scan::Recursive : Scan::Flat);
}

const MediaDirectoryCache::Listing& MediaDirectoryCache::disk35(double now, Names roots)
{
    return refresh(sony_, now, roots, {".po", ".2mg", ".2img", ".woz", ".moof"}, Scan::Sony);
}
} // namespace pom2

// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
#include "content_vfs.hpp"

#include "AtomicFileReplace.h"
#include "ReadWholeFile.h"
#include "playlist_lines.hpp"
#include "Utf8Path.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <vector>

namespace pom2::libretro {
namespace {

retro_vfs_interface* vfs = nullptr;

std::uint64_t pathHash(const std::string& text)
{
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (unsigned char c : text) { h ^= c; h *= 0x100000001b3ull; }
    return h;
}

std::string baseName(const std::string& path)
{
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string parentOf(const std::string& path)
{
    const auto slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

// `entry` relative to `folder`, "." and ".." resolved, never above the
// tree the frontend granted ("saf://tree/<id>" stays): the VFS resolves
// nothing itself.
std::string resolveVfsPath(const std::string& folder, const std::string& entry)
{
    std::string combined = folder + "/" + entry;
    for (auto& c : combined)
        if (c == '\\') c = '/';
    const auto scheme = combined.find("://");
    const std::size_t rootEnd = scheme == std::string::npos ? 0 : scheme + 3;
    // The tree the frontend granted ("saf://<tree>/") is not a path component.
    std::size_t fixed = rootEnd;
    if (fixed < combined.size()) {
        const auto slash = combined.find('/', fixed);
        fixed = slash == std::string::npos ? combined.size() : slash + 1;
    }
    std::vector<std::string> parts;
    std::string piece;
    for (std::size_t i = fixed; i <= combined.size(); ++i) {
        if (i == combined.size() || combined[i] == '/') {
            if (piece == "..") { if (!parts.empty()) parts.pop_back(); }
            else if (!piece.empty() && piece != ".") parts.push_back(piece);
            piece.clear();
        } else {
            piece += combined[i];
        }
    }
    std::string out = combined.substr(0, fixed);
    for (std::size_t i = 0; i < parts.size(); ++i) out += (i ? "/" : "") + parts[i];
    return out;
}

bool hasExtension(const std::string& path, const char* ext)
{
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string e = path.substr(dot);
    for (auto& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e == ext;
}

// One file through the VFS into `target`.
bool copyThroughVfs(const std::string& source, const std::filesystem::path& target, std::string& error)
{
    if (!vfs || !vfs->open || !vfs->read || !vfs->close) {
        error = "The frontend cannot open " + source + " (no VFS)";
        return false;
    }
    retro_vfs_file_handle* handle = vfs->open(source.c_str(), RETRO_VFS_FILE_ACCESS_READ,
                                              RETRO_VFS_FILE_ACCESS_HINT_NONE);
    if (!handle) {
        error = "The frontend could not open " + source;
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    // A fresh temporary beside the target, never a planted link: the cache
    // sits in the save folder, which a downloaded "save pack" can fill.
    const auto partial = pom2::tempSiblingPath(target);
    if (!pom2::prepareTempPath(partial, ec)) {
        vfs->close(handle);
        error = "Cannot copy " + source + ": " + ec.message();
        return false;
    }
    std::ofstream out(partial, std::ios::binary | std::ios::trunc);
    std::vector<char> buffer(1 << 16);
    bool ok = static_cast<bool>(out);
    std::uint64_t total = 0;
    while (ok) {
        const auto got = vfs->read(handle, buffer.data(), buffer.size());
        if (got < 0) { ok = false; break; }
        if (got == 0) break;
        out.write(buffer.data(), static_cast<std::streamsize>(got));
        total += static_cast<std::uint64_t>(got);
        ok = static_cast<bool>(out) && total <= (64ull << 20);   // no Apple II medium is bigger
    }
    vfs->close(handle);
    out.close();
    if (!ok || !out) {
        std::filesystem::remove(partial, ec);
        error = "Could not copy " + source + " through the frontend";
        return false;
    }
    std::filesystem::rename(partial, target, ec);
    if (ec) {
        error = "Could not keep the copy of " + source + ": " + ec.message();
        std::filesystem::remove(partial, ec);
        return false;
    }
    return true;
}

} // namespace

void initContentVfs(retro_environment_t environment)
{
    vfs = nullptr;
    if (!environment) return;
    retro_vfs_interface_info info{1, nullptr};
    if (environment(RETRO_ENVIRONMENT_GET_VFS_INTERFACE, &info) && info.iface)
        vfs = info.iface;
}

bool isLocalPath(const std::string& path)
{
    return path.find("://") == std::string::npos;
}

std::string localizeContent(const std::string& path, const std::filesystem::path& cacheRoot,
                            std::string& error)
{
    error.clear();
    if (isLocalPath(path)) return path;
    // One folder per original location: its disks keep their private copies
    // from one session to the next.
    char key[17];
    std::snprintf(key, sizeof key, "%016llx", static_cast<unsigned long long>(pathHash(parentOf(path))));
    const auto folder = cacheRoot / key;
    const auto local = folder / pom2::fsPath(baseName(path));
    if (!copyThroughVfs(path, local, error)) return {};
    if (!hasExtension(path, ".m3u")) return pom2::utf8(local);

    // A playlist names its disks relative to itself: bring each one, and
    // write the copy with the local paths.
    std::string text;
    if (pom2::readWholeFile(local, text, 64ull << 20) != pom2::FileRead::Ok) {
        error = "Cannot read the local copy of the playlist " + path;
        return {};
    }
    // Validate before opening any member. The VFS takes C strings, so an
    // embedded NUL would otherwise open only the prefix of a disk name.
    std::string_view line;
    std::size_t count = 0;
    for (playlist::Lines check(text); check.next(line);) {
        if (line.find('\0') != std::string_view::npos) {
            error = path + ": unexpected null byte";
            return {};
        }
        if (line.empty() || line.front() == '#') continue;
        if (line.front() == '|') {
            error = path + ": missing disk image path";
            return {};
        }
        if (++count > playlist::maxDisks) {
            error = path + ": more than 256 disk images";
            return {};
        }
    }
    if (!count) {
        error = path + ": playlist contains no disk images";
        return {};
    }
    std::stringstream rewritten;
    for (playlist::Lines lines(text); lines.next(line);) {
        if (line.empty() || line[0] == '#') { rewritten << line << '\n'; continue; }
        const auto bar = line.find('|');
        const std::string entry(playlist::trim(line.substr(0, bar)));
        const auto label = bar == std::string_view::npos ? std::string_view{} : line.substr(bar);
        // A playlist names disks: one naming a playlist (itself, or one that
        // names it back) would recurse until the stack ran out.
        if (hasExtension(entry, ".m3u")) {
            error = "A playlist cannot list another playlist: " + entry;
            return {};
        }
        // A relative entry, resolved by hand: the frontend's VFS (Android's
        // saf://) takes the path as it is, "./" and "../" included.
        const std::string source = isLocalPath(entry) && entry[0] != '/'
            ? resolveVfsPath(parentOf(path), entry) : entry;
        const auto copy = isLocalPath(source) ? source : localizeContent(source, cacheRoot, error);
        if (copy.empty()) return {};
        rewritten << copy << label << '\n';
    }
    // A full save storage must be said here: a playlist cut short would load
    // fewer disks, or read as a broken one.
    std::ofstream out(local, std::ios::trunc);
    out << rewritten.str();
    out.close();
    if (!out) {
        error = "Could not write the local copy of the playlist " + path;
        return {};
    }
    return pom2::utf8(local);
}

} // namespace pom2::libretro

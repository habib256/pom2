// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// libretro_content_vfs — content the core can only reach through the
// frontend's VFS (Android's saf://) is copied to a private cache. A copy that
// cannot be kept is an error, and leaves no temporary behind.

#include "TestTempPath.h"
#include "content_vfs.hpp"
#include "Utf8Path.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <string>
#include <system_error>

namespace fs = std::filesystem;
using pom2::libretro::localizeContent;

struct retro_vfs_file_handle { std::string data; std::size_t at = 0; };

namespace {

std::map<std::string, std::string> gFiles;                 // what the frontend holds
std::function<void(const std::string&)> gOnOpen;           // runs before a file opens

retro_vfs_file_handle* vfsOpen(const char* path, unsigned, unsigned)
{
    if (gOnOpen) gOnOpen(path);
    const auto it = gFiles.find(path);
    if (it == gFiles.end()) return nullptr;
    auto* handle = new retro_vfs_file_handle;
    handle->data = it->second;
    return handle;
}

int vfsClose(retro_vfs_file_handle* handle) { delete handle; return 0; }

std::int64_t vfsRead(retro_vfs_file_handle* handle, void* out, std::uint64_t length)
{
    const auto left = handle->data.size() - handle->at;
    const auto take = length < left ? static_cast<std::size_t>(length) : left;
    std::memcpy(out, handle->data.data() + handle->at, take);
    handle->at += take;
    return static_cast<std::int64_t>(take);
}

retro_vfs_interface gVfs{};

bool environment(unsigned command, void* data)
{
    if (command != RETRO_ENVIRONMENT_GET_VFS_INTERFACE) return false;
    static_cast<retro_vfs_interface_info*>(data)->iface = &gVfs;
    return true;
}

void require(bool ok, const char* what)
{
    if (ok) { std::printf("  ok: %s\n", what); return; }
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::exit(1);
}

std::string slurp(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

int regularFiles(const fs::path& root)
{
    int count = 0;
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(root, ec))
        if (entry.is_regular_file()) ++count;
    return count;
}

} // namespace

int main()
{
    gVfs.open = vfsOpen;
    gVfs.close = vfsClose;
    gVfs.read = vfsRead;
    pom2::libretro::initContentVfs(environment);

    const fs::path root = pom2test::tempDir() / "pom2_libretro_content_vfs";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root);

    gFiles["saf://tree/games/a.dsk"] = "side A";
    gFiles["saf://tree/games/b.dsk"] = "side B";
    gFiles["saf://tree/games/set.m3u"] = "a.dsk|Side A\r\nb.dsk\r\n";
    std::string error;

    // A disk, and a playlist with the disks it names.
    const std::string disk = localizeContent("saf://tree/games/a.dsk", root / "ok", error);
    require(!disk.empty() && slurp(pom2::fsPath(disk)) == "side A", "a disk is copied byte for byte");
    const std::string list = localizeContent("saf://tree/games/set.m3u", root / "ok", error);
    require(!list.empty() && error.empty(), "a playlist is copied");
    const std::string text = slurp(pom2::fsPath(list));
    require(text.find("a.dsk|Side A\n") != std::string::npos && text.find("b.dsk\n") != std::string::npos
                && text.find("saf://") == std::string::npos,
            "the copied playlist names the local disks");

    const std::string probe = "saf://tree/games/probe.m3u";
    gFiles[probe] = "#EXTM3U\ra.dsk\rb.dsk\r";
    const auto cr = localizeContent(probe, root / "probe", error);
    require(!cr.empty() && slurp(pom2::fsPath(cr)).find("b.dsk") != std::string::npos,
            "CR-only playlists retain both disks");
    unsigned opens = 0;
    gOnOpen = [&](const std::string& path) { if (path != probe) ++opens; };
    gFiles[probe] = "|Side A\n";
    require(localizeContent(probe, root / "probe", error).empty() && !error.empty(), "missing VFS path");
    gFiles[probe] = "#EXTM3U\n# no disks\n";
    require(localizeContent(probe, root / "probe", error).empty() && !error.empty(), "empty VFS playlist");
    gFiles[probe] = std::string("a.dsk\0wrong.dsk", 15);
    require(localizeContent(probe, root / "probe", error).empty() && !error.empty() && !opens,
            "a null byte cannot truncate a disk path before the VFS opens it");
    gFiles[probe].clear();
    for (unsigned i = 0; i < 257; ++i) gFiles[probe] += "a.dsk\n";
    require(localizeContent(probe, root / "probe", error).empty() && !error.empty() && !opens,
            "an overlong list is refused before copying the first disk");
    gOnOpen = nullptr;

    // The copy cannot take its name: a folder already has it.
    const fs::path folder = pom2::fsPath(disk).parent_path().filename();
    fs::create_directories(root / "taken" / folder / "a.dsk" / "inside");
    require(localizeContent("saf://tree/games/a.dsk", root / "taken", error).empty() && !error.empty(),
            "a copy that cannot be kept is an error");
    require(regularFiles(root / "taken") == 0, "and its temporary is removed");

    // The local playlist cannot be written once its disks are copied.
    const fs::path local = root / "full" / folder / "set.m3u";
    gOnOpen = [&](const std::string& path) {
        if (path != "saf://tree/games/b.dsk") return;
        std::error_code ignored;
#ifdef _WIN32
        fs::permissions(local, fs::perms::owner_write, fs::perm_options::remove, ignored);
#else
        fs::remove(local, ignored);                        // the reader keeps its open file
        fs::create_directory(local, ignored);
#endif
    };
    const std::string cut = localizeContent("saf://tree/games/set.m3u", root / "full", error);
    gOnOpen = nullptr;
    require(cut.empty() && error.find("playlist") != std::string::npos,
            "a playlist copy that cannot be written is an error");

    fs::permissions(local, fs::perms::owner_write, fs::perm_options::add, ec);
    fs::remove_all(root, ec);
    std::puts("libretro_content_vfs: OK");
    return 0;
}

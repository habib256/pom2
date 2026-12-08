// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "adtpro/AdtBootstrap.h"

#include "ResourcePaths.h"
#include "Utf8Path.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

namespace pom2 {
namespace {

namespace fs = std::filesystem;

bool readAll(const fs::path& p, std::vector<uint8_t>& out)
{
    std::error_code ec;
    const auto size = fs::file_size(p, ec);
    if (ec || size == 0 || size > (1u << 20)) return false;
    std::ifstream in(p, std::ios::binary);
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return out.size() == size;
}

} // namespace

std::shared_ptr<const AdtBootstrapFiles> loadAdtBootstrapFiles(std::string& error)
{
    // Found by the LOADER's file, not by the folder's name: on a
    // case-insensitive file system (macOS, Windows) the folder of disks
    // the user data holds answered to "adtpro" too, and the lookup, which
    // tries the user data first, took it (adt_speediboot, 2026-12-08).
    const std::string loader = findFirstResource({"adtpro/grub2.dmp", "packaging/adtpro/grub2.dmp"});
    if (loader.empty()) {
        error = "The ADTPro files are missing (adtpro/ beside POM2).";
        return nullptr;
    }
    return loadAdtBootstrapFilesFrom(utf8(fsPath(loader).parent_path()), error);
}

std::shared_ptr<const AdtBootstrapFiles> loadAdtBootstrapFilesFrom(const std::string& dir,
                                                                    std::string& error)
{
    auto files = std::make_shared<AdtBootstrapFiles>();
    const fs::path root = fsPath(dir);
    std::vector<uint8_t> loader;
    if (!readAll(root / "grub2.dmp", loader) || !readAll(root / "PDSpeed.raw", files->prodos) ||
        !readAll(root / "adtpro.raw", files->client)) {
        error = "The ADTPro folder " + dir + " lacks grub2.dmp, PDSpeed.raw or adtpro.raw.";
        return nullptr;
    }
    files->loader.assign(loader.begin(), loader.end());
    readAll(root / "vsdrive_speed.raw", files->vsdrive);   // optional: the VSDrive Speediboot
    readAll(root / "BSpeed.raw", files->basic);            // optional: BASIC.SYSTEM
    return files;
}

std::string defaultAdtFolder()
{
    std::error_code ec;
    // Not "ADTPro": the Speediboot files' folder is "adtpro", and on a
    // case-insensitive file system the two names are one.
    const fs::path folder = userDataDir() / "ADTPro disks";
    fs::create_directories(folder, ec);
    if (!fs::is_directory(folder, ec)) return {};
    const std::string disks = findFirstResource({"bundled_disks", "packaging/disks"});
    if (!disks.empty()) {
        for (const char* name : {"ADTPRO-2.1.0.DSK", "ADTPRO-2.1.0.PO", "VDRIVE-2.1.0.DSK"}) {
            const fs::path from = fsPath(disks) / name, to = folder / name;
            if (fs::exists(to, ec) || !fs::is_regular_file(from, ec)) continue;
            fs::copy_file(from, to, fs::copy_options::skip_existing, ec);
        }
    }
    return utf8(folder);
}

} // namespace pom2

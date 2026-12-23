// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "adtpro/AdtBootstrap.h"

#include "AtomicFileReplace.h"
#include "ResourcePaths.h"
#include "Utf8Path.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>

namespace pom2 {
namespace {

namespace fs = std::filesystem;

/// The files Speediboot sends state their length in 16 bits (AdtEngine,
/// kCmdFile); the loader's text is typed at the Monitor and has no such field.
constexpr std::uintmax_t kMaxSent = 0xFFFF;
constexpr std::uintmax_t kMaxLoader = 1u << 20;

bool readAll(const fs::path& p, std::vector<uint8_t>& out, std::uintmax_t maxBytes)
{
    std::error_code ec;
    const auto size = fs::file_size(p, ec);
    if (ec || size == 0 || size > maxBytes) return false;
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
    if (!readAll(root / "grub2.dmp", loader, kMaxLoader) ||
        !readAll(root / "PDSpeed.raw", files->prodos, kMaxSent) ||
        !readAll(root / "adtpro.raw", files->client, kMaxSent)) {
        error = "The ADTPro folder " + dir + " lacks grub2.dmp, PDSpeed.raw or adtpro.raw, or one is too large.";
        return nullptr;
    }
    files->loader.assign(loader.begin(), loader.end());
    readAll(root / "vsdrive_speed.raw", files->vsdrive, kMaxSent);   // optional: the VSDrive Speediboot
    readAll(root / "BSpeed.raw", files->basic, kMaxSent);            // optional: BASIC.SYSTEM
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

namespace {

std::string asciiLower(std::string s)
{
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// A name the folder lists, letter case aside (ASCII only: the look that
// spares a write, not the rule — the exclusive publish is the rule).
bool listedAnyCase(const fs::path& dir, const std::string& name)
{
    std::error_code ec;
    const std::string want = asciiLower(name);
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (asciiLower(utf8(it->path().filename())) == want) return true;
    return false;
}

} // namespace

AdtFolderCopy copyDiskIntoAdtFolder(const std::string& folder, const std::string& source,
                                    std::uintmax_t maxBytes)
{
    AdtFolderCopy out;
    std::error_code ec;
    const fs::path from = fsPath(source), dir = fsPath(folder);
    if (folder.empty() || !fs::is_directory(dir, ec)) {
        out.result = AdtFolderCopy::Result::NoFolder;
        return out;
    }
    const std::uintmax_t bytes = fs::file_size(from, ec);
    if (ec || bytes == 0 || bytes > maxBytes) {
        out.result = AdtFolderCopy::Result::Unreadable;
        return out;
    }
    if (fs::equivalent(from.parent_path(), dir, ec) && !ec) {
        out.result = AdtFolderCopy::Result::AlreadyThere;
        return out;
    }
    std::vector<uint8_t> data(static_cast<std::size_t>(bytes));
    {
        std::ifstream in(from, std::ios::binary);
        if (!in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()))) {
            out.result = AdtFolderCopy::Result::Unreadable;
            return out;
        }
    }
    const std::string stem = utf8(from.stem()), ext = utf8(from.extension());
    std::string lastError;
    for (int n = 1; n < 100; ++n) {
        const std::string name = n == 1 ? utf8(from.filename()) : stem + " (" + std::to_string(n) + ")" + ext;
        if (listedAnyCase(dir, name)) continue;
        const fs::path to = dir / fsPath(name);
        if (writeFileAtomic(to, data.data(), data.size(), ec, /*replaceExisting=*/false)) {
            out.result = AdtFolderCopy::Result::Copied;
            out.name = name;
            return out;
        }
        // Refused because the name is taken — by a file the look above did
        // not see as the same name (another case or normalisation on a
        // folding file system), or one that arrived meanwhile: that file is
        // left as it is (the publish never touches it) and the next name is
        // tried. Any other failure ends the copy.
        std::error_code probe;
        if (fs::exists(fs::symlink_status(to, probe))) continue;
        lastError = ec ? ec.message() : std::string("write failed");
        break;
    }
    out.result = AdtFolderCopy::Result::Failed;
    out.error = lastError.empty() ? std::string("no free name") : lastError;
    return out;
}

} // namespace pom2

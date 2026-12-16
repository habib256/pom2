// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskFileImport.h"

#include "AtomicFileReplace.h"
#include "DiskCopy42.h"
#include "Dos33DiskFs.h"
#include "HostFileImport.h"
#include "HostFileTag.h"
#include "ProDOSDiskFs.h"
#include "ProDOSImageFile.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>

namespace pom2 {
namespace {

std::string folded(std::string value)
{
    for (char& ch : value) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return value;
}

bool readFile(const std::string& path, std::size_t limit, std::vector<uint8_t>& bytes,
              std::string& error)
{
    std::error_code ec;
    const auto file = fsPath(path);
    if (!std::filesystem::is_regular_file(file, ec)) {
        error = "Choose a regular file: " + path;
        return false;
    }
    const auto size = std::filesystem::file_size(file, ec);
    if (ec || size > limit) {
        error = "File cannot be read or exceeds the size limit: " + path;
        return false;
    }
    bytes.resize(static_cast<std::size_t>(size));
    std::ifstream input(file, std::ios::binary);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)) ||
        input.peek() != std::char_traits<char>::eof() || input.bad()) {
        error = "Could not read the entire file: " + path;
        return false;
    }
    return true;
}

bool writeDos(const prodosfs::ImageFile& layout, const std::vector<uint8_t>& source,
              const std::string& extension, ImportedFile& file, DiskFileImport& pending,
              std::string& error)
{
    const bool wrapped = layout.kind == prodosfs::ImageFile::Kind::TwoImg;
    // The order DiskCatalog listed the volume in: only `.po` is block order
    // (dos33fs::orderForPath). The ProDOS layout calls a 140 KB `.img`,
    // `.image` or `.hdv` block order, and Dos33Disk::open keeps that hint
    // when the catalog chain does not settle the order: the import then
    // wrote another file's sectors (bug hunt 2026-12-16).
    const bool dosOrder = wrapped ? layout.twoImgDosOrder
                                  : dos33fs::orderForPath("disk" + extension) == dos33fs::SectorOrder::Dos;
    const auto raw = wrapped
        ? std::vector<uint8_t>(source.begin() + layout.dataOffset,
                               source.begin() + layout.dataOffset + layout.dataLength)
        : source;
    dos33fs::Dos33Disk disk;
    if (!disk.open(raw, dosOrder ? dos33fs::SectorOrder::Dos : dos33fs::SectorOrder::Prodos, error))
        return false;
    pending.guestPath = folded(file.name);
    pending.guestPath.erase(pending.guestPath.find_last_not_of(' ') + 1);
    const auto files = disk.list(&error);
    if (!error.empty()) return false;
    pending.replacesFile = std::any_of(files.begin(), files.end(), [&](const auto& entry) {
        return folded(entry.name) == pending.guestPath;
    });
    uint8_t dosType = static_cast<uint8_t>(dos33fs::FileType::Binary);
    (void)dos33TypeFromProdos(file.type, dosType);
    const auto type = static_cast<dos33fs::FileType>(dosType);
    if (type == dos33fs::FileType::Text) file.data = dos33fs::Dos33Disk::textToDos(file.data);
    if (!disk.writeFile(pending.guestPath, type, file.data, file.aux, error)) return false;
    if (wrapped) {
        pending.image = source;
        std::copy(disk.image().begin(), disk.image().end(), pending.image.begin() + layout.dataOffset);
    } else {
        pending.image = disk.image();
    }
    return true;
}

bool writeProdos(prodosfs::ImageFile layout, const std::vector<uint8_t>& source,
                 std::vector<uint8_t> blocks, const std::string& directory,
                 ImportedFile& file, DiskFileImport& pending, std::string& error)
{
    prodosfs::ProDOSDisk disk;
    if (!disk.open(std::move(blocks), error)) {
        if (source.size() != 143360 || layout.kind == prodosfs::ImageFile::Kind::TwoImg ||
            !prodosfs::readImageFile(source, layout.kind == prodosfs::ImageFile::Kind::DosOrder ? ".po" : ".do",
                                     layout, blocks, error) ||
            !disk.open(std::move(blocks), error)) return false;
    }
    std::vector<prodosfs::Entry> entries;
    if (!disk.list(directory, entries, error)) return false;
    const std::string name = folded(file.name);
    pending.replacesFile = std::any_of(entries.begin(), entries.end(), [&](const auto& entry) {
        return folded(entry.name) == name;
    });
    pending.guestPath = directory + name;
    // Dated now, as ProDOS dates a file it creates and as `pom2_prodos put`
    // does; left at 0 the file read "<NO DATE>" in a CATALOG.
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    const bool dated = localtime_s(&local, &now) == 0;
#else
    const bool dated = localtime_r(&now, &local) != nullptr;
#endif
    if (dated)
        disk.setTimestamp(prodosfs::packDate(local.tm_year + 1900, local.tm_mon + 1, local.tm_mday),
                          prodosfs::packTime(local.tm_hour, local.tm_min));
    if (file.type == 0x04) file.data = textToProdos(file.data);
    if (!disk.writeFile(pending.guestPath, file.type, file.aux, file.data, error)) return false;
    pending.image = prodosfs::writeImageFile(layout, disk.image());
    if (!pending.image.empty()) return true;
    error = "The image format cannot store the updated volume";
    return false;
}

} // namespace

bool DiskFileImport::supports(const std::string& path)
{
    const auto ext = folded(utf8(fsPath(path).extension()));
    return ext == ".DSK" || ext == ".DO" || ext == ".PO" || ext == ".HDV" ||
           ext == ".IMAGE" || ext == ".IMG" || ext == ".2MG" || ext == ".2IMG";
}

bool DiskFileImport::prepare(const std::string& path, const std::string& filesystem,
                             const std::string& directory, const std::string& hostFile, std::string& error)
{
    *this = {};
    error.clear();
    if (!supports(path) || (filesystem != "DOS" && filesystem != "ProDOS")) {
        error = "Import requires a DOS 3.3 or ProDOS sector or block image";
        return false;
    }
    std::error_code ec;
    const auto target = std::filesystem::canonical(fsPath(path), ec);
    if (ec) {
        error = "Cannot find the disk image: " + ec.message();
        return false;
    }
    const auto targetPath = utf8(target);
    if (mediaFileIsReadOnly(targetPath)) {
        error = "The disk image is read-only";
        return false;
    }
    if (std::filesystem::equivalent(target, fsPath(hostFile), ec)) {
        error = "Choose a host file other than the disk image";
        return false;
    }
    std::vector<uint8_t> source, data;
    if (!readFile(targetPath, 64u << 20, source, error) ||
        !readFile(hostFile, 0xFFFFFFu, data, error)) return false;
    if (diskcopy42::hasDiskCopy42Header(source)) {
        error = "Import requires a raw or 2IMG image";
        return false;
    }
    auto ext = utf8(fsPath(path).extension());
    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    prodosfs::ImageFile layout;
    std::vector<uint8_t> blocks;
    if (!prodosfs::readImageFile(source, ext, layout, blocks, error)) return false;
    if (layout.locked) {
        error = "The 2IMG disk is write-protected";
        return false;
    }
    ImportedFile file;
    if (!importHostFile(hostFile, data, file, error)) return false;
    if (file.name.find_first_of("/\\") != std::string::npos) {
        error = "The host file name must describe a single Apple II file";
        return false;
    }
    DiskFileImport pending;
    pending.imagePath = path;
    pending.target_ = target;
    pending.original = stampMediaFile(targetPath, source.data(), source.size());
    if (!pending.original.known || pending.original.size != source.size()) {
        error = "The disk image changed while it was being read";
        return false;
    }
    pending.note = std::move(file.note);
    const bool written = filesystem == "DOS" ? writeDos(layout, source, ext, file, pending, error)
        : writeProdos(std::move(layout), source, std::move(blocks), directory, file, pending, error);
    if (!written) return false;
    *this = std::move(pending);
    return true;
}

bool DiskFileImport::commit(bool replace, std::string& error) const
{
    if (image.empty() || !original.known) {
        error = "Choose a host file to import";
        return false;
    }
    if (replacesFile && !replace) {
        error = "A file named " + guestPath + " already exists";
        return false;
    }
    const auto targetPath = utf8(target_);
    const auto temp = tempSiblingPath(target_);
    std::error_code ec;
    if (!prepareTempPath(temp, ec)) {
        error = ec.message();
        return false;
    }
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
    out.close();
    if (!out) {
        error = "Could not write the updated disk image";
    } else {
        const MediaCommitLock lock(mediaPathKey(targetPath));
        if (std::filesystem::canonical(fsPath(imagePath), ec) != target_ || ec) {
            error = "The disk image path changed. Choose the file again.";
        } else if (mediaFileIsReadOnly(targetPath)) {
            error = "The disk image is read-only";
        } else if (!matchesMediaVersion(stampMediaFile(targetPath, true), original)) {
            error = "The disk image changed. Choose the file again to import into the latest version.";
        } else if (replaceMediaFileAtomic(temp, target_, ec)) {
            error.clear();
            return true;
        } else {
            error = "Could not replace the disk image: " + ec.message();
        }
    }
    std::filesystem::remove(temp, ec);
    return false;
}

} // namespace pom2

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
#include <set>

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
              const std::string& extension, std::vector<ImportedFile>& files, bool nativeText, DiskFileImport& pending,
              std::string& error, const DiskFileImport::Edit& edit)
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
    if (edit && !edit(nullptr, &disk, error)) return false;
    const auto existing = disk.list(&error);
    if (!error.empty()) return false;
    for (auto& file : files) {
        pending.guestPath = file.name;
        pending.destinations.push_back(file.name);
        if (std::any_of(existing.begin(), existing.end(), [&](const auto& entry) {
                return folded(entry.name) == file.name;
            })) pending.replacements.push_back(file.name);
        uint8_t dosType = static_cast<uint8_t>(dos33fs::FileType::Binary);
        (void)dos33TypeFromProdos(file.type, dosType);
        const auto type = static_cast<dos33fs::FileType>(dosType);
        if (!nativeText && type == dos33fs::FileType::Text) file.data = dos33fs::Dos33Disk::textToDos(file.data);
        if (!disk.writeFile(file.name, type, file.data, file.aux, error)) return false;
    }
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
                 std::vector<ImportedFile>& files, bool nativeText, DiskFileImport& pending,
                 std::string& error, const std::string& newDirectory, const DiskFileImport::Edit& edit)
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
    if (edit && (!edit(&disk, nullptr, error) || !disk.verify(error))) return false;
    if (!newDirectory.empty()) {
        pending.guestPath = directory + folded(newDirectory);
        if (!disk.makeDirectory(pending.guestPath, error)) return false;
    }
    for (auto& file : files) {
        pending.guestPath = directory + file.name;
        pending.destinations.push_back(pending.guestPath);
        if (std::any_of(entries.begin(), entries.end(), [&](const auto& entry) {
                return folded(entry.name) == file.name;
            })) pending.replacements.push_back(pending.guestPath);
        if (!nativeText && file.type == 0x04) file.data = textToProdos(file.data);
        if (!disk.writeFile(pending.guestPath, file.type, file.aux, file.data, error)) return false;
    }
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
    ImportedFile file;
    if (!fromHost(path, hostFile, file, error)) return false;
    std::vector<ImportedFile> files;
    files.push_back(std::move(file));
    return prepareFiles(path, filesystem, directory, std::move(files), error);
}

bool DiskFileImport::fromHost(const std::string& path, const std::string& hostFile,
                              ImportedFile& file, std::string& error)
{
    std::error_code ec;
    if (std::filesystem::equivalent(fsPath(path), fsPath(hostFile), ec)) {
        error = "Choose a host file other than the disk image";
        return false;
    }
    std::vector<uint8_t> data;
    return readFile(hostFile, 0xFFFFFFu, data, error) && importHostFile(hostFile, data, file, error);
}

bool DiskFileImport::prepareFiles(const std::string& path, const std::string& filesystem,
                                   const std::string& directory, std::vector<ImportedFile> files,
                                   std::string& error, bool nativeText)
{
    return prepareChange(path, filesystem, directory, std::move(files), error, nativeText, {});
}

bool DiskFileImport::prepareDirectory(const std::string& path, const std::string& directory,
                                      const std::string& name, std::string& error)
{
    if (name.empty() || name.find_first_of("/\\") != std::string::npos || name.find('\0') != std::string::npos) {
        *this = {};
        error = "Enter one ProDOS directory name";
        return false;
    }
    return prepareChange(path, "ProDOS", directory, {}, error, false, name);
}

bool DiskFileImport::stage(const std::string& path, const std::string& filesystem,
                           const Edit& edit, std::string& error)
{
    return prepareChange(path, filesystem, {}, {}, error, false, {}, edit);
}

bool DiskFileImport::openTarget(const std::string& path, std::vector<uint8_t>& source, std::string& error)
{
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
    if (!readFile(targetPath, 64u << 20, source, error)) return false;
    if (diskcopy42::hasDiskCopy42Header(source)) {
        error = "Import requires a raw or 2IMG image";
        return false;
    }
    imagePath = path;
    target_ = target;
    original = stampMediaFile(targetPath, source.data(), source.size());
    if (!original.known || original.size != source.size()) {
        error = "The disk image changed while it was being read";
        return false;
    }
    return true;
}

namespace {
// A 140 KB image from one sector order to another (Prodos is block order).
std::vector<uint8_t> reorder(const std::vector<uint8_t>& image, cpmfs::SectorOrder from, cpmfs::SectorOrder to)
{
    const auto position = [](cpmfs::SectorOrder order, std::size_t sector) -> std::size_t {
        return order == cpmfs::SectorOrder::Prodos ? cpmfs::kDosToProdos[sector]
             : order == cpmfs::SectorOrder::Cpm ? cpmfs::kDosToCpm[sector] : sector;
    };
    std::vector<uint8_t> out(image.size());
    for (std::size_t track = 0; track < 35; ++track)
        for (std::size_t s = 0; s < 16; ++s)
            std::copy_n(image.begin() + std::ptrdiff_t((track*16 + position(from, s))*256), 256,
                        out.begin() + std::ptrdiff_t((track*16 + position(to, s))*256));
    return out;
}
}

bool DiskFileImport::stageBlocks(const std::string& path, const std::vector<uint8_t>& before,
                                 const std::vector<uint8_t>& after, std::optional<cpmfs::SectorOrder> order,
                                 std::string& error)
{
    using cpmfs::SectorOrder;
    *this = {};
    error.clear();
    auto ext = folded(utf8(fsPath(path).extension()));
    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if ((!supports(path) && ext != ".cpm") || before.empty() || before.size() != after.size()) {
        error = "Editing requires a sector or block image";
        return false;
    }
    DiskFileImport pending;
    std::vector<uint8_t> source, blocks;
    if (!pending.openTarget(path, source, error)) return false;
    prodosfs::ImageFile layout;
    if (!prodosfs::readImageFile(source, ext, layout, blocks, error)) return false;
    if (layout.locked) {
        error = "The 2IMG disk is write-protected";
        return false;
    }
    const bool wrapped = layout.kind == prodosfs::ImageFile::Kind::TwoImg;
    const std::size_t offset = wrapped ? layout.dataOffset : 0;
    const std::size_t length = wrapped ? layout.dataLength : source.size();
    const std::vector<uint8_t> payload(source.begin() + std::ptrdiff_t(offset),
                                       source.begin() + std::ptrdiff_t(offset + length));
    std::vector<uint8_t> written;
    if (payload.size() == cpmfs::kImageBytes) {
        // The image's own order first: a nearly empty disk can read the same
        // in two orders, and the other one would put the new sectors astray.
        const bool dosOrder = layout.kind == prodosfs::ImageFile::Kind::DosOrder || layout.twoImgDosOrder;
        std::vector<SectorOrder> orders;
        if (order) orders.push_back(*order);
        else orders = {dosOrder ? SectorOrder::Dos : SectorOrder::Prodos,
                       dosOrder ? SectorOrder::Prodos : SectorOrder::Dos};
        for (const auto candidate : orders)
            if (written.empty() && reorder(payload, candidate, SectorOrder::Prodos) == before)
                written = reorder(after, SectorOrder::Prodos, candidate);
    } else if (payload == before) written = after;
    if (written.size() != payload.size()) {
        error = "Disk changed. Refresh before editing.";
        return false;
    }
    pending.image = source;
    std::copy(written.begin(), written.end(), pending.image.begin() + std::ptrdiff_t(offset));
    pending.previous = std::move(source);
    *this = std::move(pending);
    return true;
}

bool DiskFileImport::prepareChange(const std::string& path, const std::string& filesystem,
                                    const std::string& directory, std::vector<ImportedFile> files,
                                    std::string& error, bool nativeText, const std::string& newDirectory, const Edit& edit)
{
    *this = {};
    error.clear();
    if (!supports(path) || (filesystem != "DOS" && filesystem != "ProDOS")) {
        error = "Import requires a DOS 3.3 or ProDOS sector or block image";
        return false;
    }
    DiskFileImport pending;
    std::vector<uint8_t> source;
    if (!pending.openTarget(path, source, error)) return false;
    auto ext = utf8(fsPath(path).extension());
    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (files.empty() && newDirectory.empty() && !edit) { error = "Select a file first"; return false; }
    std::set<std::string> names;
    for (auto& file : files) {
        if (file.name.empty() || file.name.find_first_of("/\\") != std::string::npos ||
            file.name.find('\0') != std::string::npos) {
            error = "Choose a single Apple II file name";
            return false;
        }
        file.name = folded(file.name);
        if (filesystem == "DOS") file.name.erase(file.name.find_last_not_of(' ') + 1);
        if (!names.insert(file.name).second) {
            error = "Multiple files map to " + file.name;
            return false;
        }
    }
    prodosfs::ImageFile layout;
    std::vector<uint8_t> blocks;
    if (!prodosfs::readImageFile(source, ext, layout, blocks, error)) return false;
    if (layout.locked) {
        error = "The 2IMG disk is write-protected";
        return false;
    }
    if (!files.empty()) pending.note = std::move(files.front().note);
    const bool written = filesystem == "DOS"
        ? writeDos(layout, source, ext, files, nativeText, pending, error, edit)
        : writeProdos(std::move(layout), source, std::move(blocks), directory, files, nativeText, pending, error, newDirectory, edit);
    if (!written) return false;
    pending.previous = std::move(source);
    pending.replacesFile = !pending.replacements.empty();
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
    std::vector<uint8_t> check;
    if (!out || !readFile(utf8(temp), 64u << 20, check, error) || check != image) {
        error = "Updated image failed readback";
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

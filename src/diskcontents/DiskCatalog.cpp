// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskCatalog.h"

#include "ProDOSImageFile.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <utility>

namespace pom2 {
namespace {

bool inventory(const prodosfs::ProDOSDisk& disk, std::vector<DiskCatalog::File>& files,
               std::string& error)
{
    std::vector<std::string> pending{std::string{}};
    std::set<uint16_t> visited{2};
    while (!pending.empty()) {
        std::string parent = std::move(pending.back());
        pending.pop_back();
        std::vector<prodosfs::Entry> entries;
        if (!disk.list(parent, entries, error)) return false;
        for (const auto& entry : entries) {
            if (entry.name.empty() || entry.name.find('/') != std::string::npos ||
                files.size() >= 65536) {
                error = "Invalid or oversized disk catalog";
                return false;
            }
            const std::string path = parent.empty() ? entry.name : parent + '/' + entry.name;
            if (entry.isDirectory) {
                if (!visited.insert(entry.keyPointer).second || path.size() > 1024) {
                    error = "Cyclic, aliased or excessively deep ProDOS directory: " + path;
                    return false;
                }
                pending.push_back(path);
            }
            files.push_back({path, entry.isDirectory ? 0u : entry.eof,
                             entry.auxType, entry.fileType, entry.access, entry.isDirectory});
        }
    }
    return true;
}
}

bool DiskCatalog::supportsPath(const std::string& path)
{
    auto ext = utf8(fsPath(path).extension());
    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return ext == ".dsk" || ext == ".do" || ext == ".po" || ext == ".hdv" ||
           ext == ".image" || ext == ".2mg" || ext == ".2img" || ext == ".img";
}

bool DiskCatalog::open(const std::string& path, std::string& error)
{
    const auto hostPath = fsPath(path);
    std::error_code ec;
    const bool regular = std::filesystem::is_regular_file(hostPath, ec);
    const auto size = regular ? std::filesystem::file_size(hostPath, ec) : 0;
    if (ec || size == 0 || size > (64u << 20)) {
        error = "Cannot read image or its size is outside the 64 MiB limit: " + path;
        return false;
    }
    std::vector<uint8_t> image(static_cast<std::size_t>(size));
    std::ifstream input(hostPath, std::ios::binary);
    if (!input.read(reinterpret_cast<char*>(image.data()), static_cast<std::streamsize>(image.size())) ||
        input.peek() != std::char_traits<char>::eof() || input.bad()) {
        error = "Image could not be read completely: " + path;
        return false;
    }

    DiskCatalog candidate;
    auto ext = utf8(hostPath.extension());
    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    prodosfs::ImageFile container;
    std::vector<uint8_t> blocks;
    auto& pro = candidate.disk_.emplace<prodosfs::ProDOSDisk>();
    const bool decoded = prodosfs::readImageFile(image, ext, container, blocks, error);
    if (ext == ".2mg" || ext == ".2img") {
        if (!decoded) return false;
        if (container.kind != prodosfs::ImageFile::Kind::TwoImg) {
            error = "Missing 2IMG header: " + path;
            return false;
        }
    }
    bool isProDOS = decoded && pro.open(std::move(blocks), error);
    if (!isProDOS && decoded && image.size() == 143360 &&
        container.kind != prodosfs::ImageFile::Kind::TwoImg) {
        const auto alternate = container.kind == prodosfs::ImageFile::Kind::DosOrder ? ".po" : ".do";
        isProDOS = prodosfs::readImageFile(image, alternate, container, blocks, error) &&
                  pro.open(std::move(blocks), error);
    }
    if (isProDOS) {
        candidate.volume_ = pro.volumeName() + " (ProDOS)";
        if (!inventory(pro, candidate.files_, error)) return false;
    } else {
        auto& dos = candidate.disk_.emplace<dos33fs::Dos33Disk>();
        auto order = dos33fs::orderForPath(path);
        if (decoded && container.kind == prodosfs::ImageFile::Kind::TwoImg) {
            order = dos33fs::orderForPath(container.twoImgDosOrder ? "disk.do" : "disk.po");
            image = std::vector<uint8_t>(image.begin() + container.dataOffset,
                                         image.begin() + container.dataOffset + container.dataLength);
        }
        if (!dos.open(std::move(image), order, error)) {
            error = "No readable ProDOS or DOS 3.3 volume in " + path;
            return false;
        }
        candidate.volume_ = "DOS 3.3 volume " + std::to_string(dos.volume());
        const auto entries = dos.list(&error);
        if (!error.empty()) return false;
        for (const auto& entry : entries) {
            std::vector<uint8_t> raw;
            if (!dos.readFile(entry.name, raw, error)) return false;
            uint16_t address = 0;
            const auto payload = dos33fs::Dos33Disk::payload(entry.type, raw, &address);
            candidate.files_.push_back({entry.name, static_cast<uint32_t>(payload.size()),
                                        address, entry.type, static_cast<uint8_t>(entry.locked), false});
        }
    }
    auto& files = candidate.files_;
    const auto byPath = [](const File& a, const File& b) { return a.path < b.path; };
    std::sort(files.begin(), files.end(), byPath);
    if (std::adjacent_find(files.begin(), files.end(), [](const File& a, const File& b) {
            return a.path == b.path;
        }) != files.end()) {
        error = "Disk catalog has duplicate paths";
        return false;
    }
    candidate.opened_ = true;
    *this = std::move(candidate);
    error.clear();
    return true;
}

bool DiskCatalog::read(const std::string& path, std::vector<uint8_t>& bytes, std::string& error) const
{
    if (!opened_) { error = "Open an image first"; return false; }
    if (const auto* pro = std::get_if<prodosfs::ProDOSDisk>(&disk_))
        return pro->readFile(path, bytes, nullptr, error);
    const auto& dos = std::get<dos33fs::Dos33Disk>(disk_);
    const auto file = std::lower_bound(files_.begin(), files_.end(), path,
                                      [](const File& f, const std::string& key) { return f.path < key; });
    if (file == files_.end() || file->path != path) { error = "File not found: " + path; return false; }
    std::vector<uint8_t> raw;
    if (!dos.readFile(path, raw, error)) return false;
    bytes = dos33fs::Dos33Disk::payload(file->type, raw);
    return true;
}

const std::vector<uint8_t>* DiskCatalog::prodosBlocks() const
{
    return isProDOS() ? &std::get<prodosfs::ProDOSDisk>(disk_).image() : nullptr;
}

bool DiskCatalog::compare(const DiskCatalog& after, std::vector<Difference>& changes, std::string& error) const
{
    if (!opened_ || !after.opened_ || disk_.index() != after.disk_.index()) {
        error = "Compare two open images with the same filesystem";
        return false;
    }
    std::vector<Difference> result;
    std::size_t i = 0, j = 0;
    uint64_t remaining = 512u << 20;
    while (i < files_.size() || j < after.files_.size()) {
        if (j == after.files_.size() || (i < files_.size() && files_[i].path < after.files_[j].path)) {
            result.push_back({Change::Removed, files_[i++].path, "Only in the first image"});
            continue;
        }
        if (i == files_.size() || after.files_[j].path < files_[i].path) {
            result.push_back({Change::Added, after.files_[j++].path, "Only in the second image"});
            continue;
        }
        const auto& a = files_[i++];
        const auto& b = after.files_[j++];
        std::string reason;
        const auto addReason = [&](const std::string& part) {
            if (!reason.empty()) reason += ", ";
            reason += part;
        };
        if (a.directory != b.directory) addReason("File or directory kind");
        if (a.type != b.type) addReason("File type");
        if (a.aux != b.aux) addReason(isProDOS() ? "Auxiliary type" : "Load address");
        if (a.access != b.access) addReason("Access flags");
        if (a.size != b.size)
            addReason("Size " + std::to_string(a.size) + " to " + std::to_string(b.size) + " bytes");
        if (reason.empty() && !a.directory) {
            if (2ull * a.size > remaining) { error = "File comparison exceeds the read budget"; return false; }
            remaining -= 2ull * a.size;
            std::vector<uint8_t> left, right;
            if (!read(a.path, left, error) || !after.read(b.path, right, error)) {
                error = a.path + ": " + error;
                return false;
            }
            const auto first = std::mismatch(left.begin(), left.end(), right.begin(), right.end());
            if (first.first != left.end() || first.second != right.end())
                addReason("Contents differ at byte " + std::to_string(first.first - left.begin()));
        }
        if (!reason.empty()) result.push_back({Change::Modified, a.path, std::move(reason)});
    }
    changes = std::move(result);
    error.clear();
    return true;
}
}

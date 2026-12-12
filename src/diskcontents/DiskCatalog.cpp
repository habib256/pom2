// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskCatalog.h"
#include "DiskImage.h"
#include "DiskCopy42.h"
#include "MacBinary.h"

#include "ProDOSImageFile.h"
#include "Utf8Path.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <utility>

namespace pom2 {
namespace {

std::string foldedName(std::string name)
{
    for (char& c : name) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return name;
}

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
        std::set<std::string> names;
        for (const auto& entry : entries) {
            if (entry.name.empty() || entry.name.find('/') != std::string::npos ||
                files.size() >= 65536) {
                error = "Invalid or oversized disk catalog";
                return false;
            }
            const std::string path = parent.empty() ? entry.name : parent + '/' + entry.name;
            // Title lines: a second entry of one name, or a name with blanks.
            // A lookup by name cannot reach them, so they are only listed.
            const bool reachable = names.insert(foldedName(entry.name)).second &&
                std::all_of(entry.name.begin(), entry.name.end(), [](char c) { return c > ' ' && c < 0x7F; });
            if (entry.isDirectory && reachable) {
                if (!visited.insert(entry.keyPointer).second || path.size() > 1024) {
                    error = "Cyclic, aliased or excessively deep ProDOS directory: " + path;
                    return false;
                }
                pending.push_back(path);
            }
            files.push_back({path, entry.isDirectory ? 0u : entry.eof,
                             entry.auxType, entry.fileType, entry.access, entry.isDirectory, 0, reachable});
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
           ext == ".image" || ext == ".2mg" || ext == ".2img" || ext == ".img" ||
           ext == ".nib" || ext == ".nb2" || ext == ".dc" || ext == ".dc42" || ext == ".cpm" || ext == ".d13" || ext == ".woz";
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

    return openBytes(std::move(image), path, error);
}

bool DiskCatalog::openBytes(std::vector<uint8_t> image, const std::string& path, std::string& error)
{
    DiskCatalog candidate;
    auto ext = utf8(fsPath(path).extension());
    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    // A MacBinary wrapper, stripped as the drive's loader does (DiskImage::
    // detectFormat): only when it reveals a disk and the file is not one.
    const auto diskSize = [](std::size_t n) { return n == 143360 || n == 116480 || n == 819200; };
    if (const auto fork = macbinary::dataForkOffset(image.data(), image.size()); fork && !diskSize(image.size())) {
        const auto length = macbinary::dataForkLength(image.data(), image.size());
        if (diskSize(length) && length <= image.size() - fork) {
            image.erase(image.begin(), image.begin() + static_cast<std::ptrdiff_t>(fork));
            image.resize(length);
        }
    }
    prodosfs::ImageFile container;
    std::vector<uint8_t> blocks;
    std::vector<bool> present;
    if (ext == ".dc" || ext == ".dc42" || diskcopy42::hasDiskCopy42Header(image)) {
        if (!diskcopy42::unwrap(image, blocks, error)) return false;
        image = std::move(blocks);
        ext = ".po";
    }
    const bool woz = ext == ".woz" || (image.size() >= 4 &&
        (std::equal(image.begin(), image.begin()+4, "WOZ1") ||
         std::equal(image.begin(), image.begin()+4, "WOZ2")));
    const bool nibbleContainer = image.size() >= 16 &&
        std::equal(image.begin(), image.begin() + 4, "2IMG") &&
        image[12] == 2 && image[13] == 0 && image[14] == 0 && image[15] == 0;
    const bool nibbleImage = ext == ".nib" || ext == ".nb2" || nibbleContainer;
    if (woz || nibbleImage) {
        std::vector<uint8_t> sectors;
        if (!DiskImage::catalogSectors(std::move(image), path, nibbleImage, sectors, present, error)) return false;
        image = std::move(sectors);
        ext = ".do";
    }
    if (!prodosfs::readImageFile(image, ext, container, blocks, error)) return false;
    const bool wrapped = container.kind == prodosfs::ImageFile::Kind::TwoImg;
    if (wrapped) {
        ext = container.twoImgDosOrder ? ".do" : ".po";
        image.assign(container.container.begin()+container.dataOffset,
                     container.container.begin()+container.dataOffset+container.dataLength);
    }
    const auto add = [&](std::string format, std::string volume, Disk disk, std::vector<File> files) {
        for (auto& f : files) {
            f.view = candidate.views_.size();
            candidate.files_.push_back(std::move(f));
        }
        if (!candidate.volume_.empty()) candidate.volume_ += " + ";
        candidate.volume_ += volume;
        candidate.views_.push_back({std::move(format), std::move(disk)});
    };
    const auto addLegacy = [&](LegacyCatalog disk) {
        std::vector<File> files;
        for (const auto& e : disk.entries)
            files.push_back({e.name, e.length, e.aux, e.type, 0, false, 0, e.readable});
        auto format = disk.format, label = disk.volume + " (" + format + ")";
        add(format, label, std::move(disk), std::move(files));
    };
    const bool complete = std::find(present.begin(), present.end(), false) == present.end();
    bool partitions = false;
    if (complete) {
        prodosfs::ProDOSDisk pro;
        LegacyCatalog pascal;
        bool hasPro = pro.open(blocks, error, true), hasPascal = pascal.pascalVolume(blocks);
        if (!wrapped && !woz && image.size() == 143360 && (!hasPro || !hasPascal)) {
            const auto alternate = container.kind == prodosfs::ImageFile::Kind::DosOrder ? ".po" : ".do";
            prodosfs::ImageFile other;
            if (prodosfs::readImageFile(image, alternate, other, blocks, error)) {
                if (!hasPro) hasPro = pro.open(blocks, error, true);
                if (!hasPascal) hasPascal = pascal.pascalVolume(blocks);
            }
        }
        if (hasPro) {
            std::vector<File> files;
            if (!inventory(pro, files, error)) return false;
            const bool sos = std::any_of(files.begin(), files.end(), [](const File& f) {
                return f.path == "SOS.KERNEL" && f.type == 0x0c;
            });
            auto label = pro.volumeName() + (sos ? " (Apple /// SOS)" : " (ProDOS)");
            add("ProDOS", label, std::move(pro), std::move(files));
        }
        if (hasPascal) addLegacy(std::move(pascal));
        const auto addDos = [&](dos33fs::Dos33Disk dos, const std::string& view, const std::string& system) {
            error.clear();
            const auto entries = dos.list(&error);
            if (!error.empty()) return false;
            std::vector<File> files;
            std::set<std::string> names;
            // A crafted T/S list makes one file 16 MB of holes, and a catalog
            // can repeat it for seconds of work: what is read here is bounded.
            std::size_t budget = std::size_t{64} << 20;
            for (const auto& entry : entries) {
                std::vector<uint8_t> raw;
                // A second entry of one name (a title line) is only listed: a
                // read by name reaches the first.
                if (!names.insert(entry.name).second || !budget ||
                    !dos.readFile(entry.name, raw, error)) {
                    // DOS catalogs can include display-only entries without a T/S list.
                    files.push_back({entry.name, 0, 0, entry.type,
                                     static_cast<uint8_t>(entry.locked), false, 0, false});
                    continue;
                }
                budget -= std::min(budget, raw.size());
                uint16_t address = 0;
                const auto payload = dos33fs::Dos33Disk::payload(entry.type, raw, &address);
                files.push_back({entry.name, static_cast<uint32_t>(payload.size()), address,
                                 entry.type, static_cast<uint8_t>(entry.locked)});
            }
            auto label = system + " volume " + std::to_string(dos.volume());
            add(view, label, std::move(dos), std::move(files));
            return true;
        };
        dos33fs::Dos33Disk dos;
        if (image.size() == 143360 && dos.open(image, dos33fs::orderForPath("disk"+ext), error)) {
            if (!addDos(std::move(dos), "DOS", "DOS 3.3")) return false;
        } else if (image.size() == 35*13*256 && dos.openLegacy(image)) {
            if (!addDos(std::move(dos), "DOS 3.2", "DOS 3.2")) return false;
        } else if (image.size() == 819200) {
            // [D] Casso c57c591, UniDosLayout::TryPair. Both VTOCs must agree
            // with their geometry before offering either half as a DOS volume.
            for (bool interleaved : {false, true}) {
                std::array<dos33fs::Dos33Disk, 2> volumes;
                bool pair = true;
                for (unsigned part = 0; part < 2; ++part) {
                    std::vector<uint8_t> bytes(409600);
                    for (unsigned sector = 0; sector < 1600; ++sector) {
                        auto offset = interleaved ? sector*512 + (1-part)*256 : part*409600 + sector*256;
                        std::copy_n(image.begin()+offset, 256, bytes.begin()+sector*256);
                    }
                    if (!volumes[part].openLegacy(std::move(bytes))) { pair = false; break; }
                }
                if (!pair) continue;
                const std::string system = interleaved ? "OzDOS" :
                    image[17*32*256+2] == 15 ? "AmDOS" : "UniDOS";
                for (unsigned i = 0; i < volumes.size(); ++i) {
                    const auto name = system + " " + std::to_string(i+1);
                    if (!addDos(std::move(volumes[i]), name, name)) return false;
                }
                partitions = true;
                break;
            }
        }
        cpmfs::CpmDisk cpm;
        if (image.size() == 143360 && cpm.open(image, cpmfs::orderForPath("disk"+ext), error)) {
            std::vector<File> files;
            for (const auto& e : cpm.list())
                files.push_back({std::to_string(e.user)+"/"+e.name, e.bytes, 0, 0,
                                 uint8_t(e.readOnly | (e.system << 1))});
            // An uninitialized track full of zeros also resembles an empty directory.
            if (!files.empty() || ext == ".cpm")
                add("CPM", "CP/M", std::move(cpm), std::move(files));
        }
    }
    LegacyCatalog rdos;
    if (ext == ".po" && image.size() == 143360)
        image = prodosfs::blockOrderToDosOrder(image);
    if (rdos.rdos(image, present)) addLegacy(std::move(rdos));
    if (complete && candidate.views_.empty()) {
        LegacyCatalog special;
        if (special.gutenberg(image) || special.infocom(image))
            addLegacy(std::move(special));
    }
    if (candidate.views_.empty()) {
        error = "No readable filesystem in " + path;
        return false;
    }
    // A DOS name of blanks, or a CP/M one after its user number. "NAME/" is a
    // DOS name like another.
    for (auto& f : candidate.files_)
        if (f.path.empty() || (f.path.back() == '/' && f.path.find_first_not_of("0123456789") == f.path.size() - 1)) {
            f.path += "(blank)";
            f.readable = false;
        }
    if (candidate.views_.size() > 1) {
        if (!partitions) candidate.volume_ = "Hybrid: " + candidate.volume_;
        for (auto& f : candidate.files_)
            f.path = candidate.views_[f.view].format + "/" + f.path;
    }
    auto& files = candidate.files_;
    const auto byPath = [](const File& a, const File& b) { return a.path < b.path; };
    // Catalogs decorated with repeated title lines are common (Beagle Bros,
    // MacroWorks): refusing the disk for them hid every real file. The first
    // entry of a name keeps it, the next ones are numbered and only listed.
    std::set<std::string> taken;
    for (auto& f : files) {
        if (taken.insert(f.path).second) continue;
        const std::string name = f.path;
        for (int n = 2; !taken.insert(f.path).second; ++n) f.path = name + " (" + std::to_string(n) + ")";
        f.readable = false;
    }
    std::sort(files.begin(), files.end(), byPath);
    candidate.opened_ = true;
    *this = std::move(candidate);
    error.clear();
    return true;
}

bool DiskCatalog::read(const std::string& path, std::vector<uint8_t>& bytes, std::string& error) const
{
    if (!opened_) { error = "Open an image first"; return false; }
    std::string name = path;
    const View* view = &views_.front();
    if (views_.size() > 1) {
        const auto slash = path.find('/');
        const auto label = path.substr(0, slash);
        auto it = std::find_if(views_.begin(), views_.end(), [&](const View& v) { return v.format == label; });
        if (slash == std::string::npos || it == views_.end()) { error = "Choose a filesystem"; return false; }
        view = &*it;
        name = path.substr(slash+1);
    }
    if (const auto* pro = std::get_if<prodosfs::ProDOSDisk>(&view->disk))
        return pro->readFile(name, bytes, nullptr, error);
    if (const auto* legacy = std::get_if<LegacyCatalog>(&view->disk)) {
        for (const auto& e : legacy->entries) if (e.name == name) {
            if (!e.readable) { error = "File extent is invalid or contains unverified sectors"; return false; }
            bytes.assign(legacy->data.begin()+e.offset, legacy->data.begin()+e.offset+e.length);
            error.clear();
            return true;
        }
        error = "File not found"; return false;
    }
    if (const auto* cpm = std::get_if<cpmfs::CpmDisk>(&view->disk)) {
        for (const auto& e : cpm->list())
            if (std::to_string(e.user)+"/"+e.name == name) return cpm->readFile(e.user, e.name, bytes, error);
        error = "File not found"; return false;
    }
    const auto& dos = std::get<dos33fs::Dos33Disk>(view->disk);
    dos33fs::FileInfo file;
    std::vector<uint8_t> raw;
    if (!dos.readFile(name, raw, error, &file)) return false;
    bytes = dos33fs::Dos33Disk::payload(file.type, raw);
    return true;
}

bool DiskCatalog::readDosRecords(const File& file,std::vector<uint8_t>& bytes,std::string& error) const
{
    if (!opened_ || file.view >= views_.size()) { error="Open an image first";return false; }
    const auto* dos=std::get_if<dos33fs::Dos33Disk>(&views_[file.view].disk);
    if (!dos || file.type!=0) return read(file.path,bytes,error);
    const auto path=views_.size()>1 ? file.path.substr(file.path.find('/')+1) : file.path;
    return dos->readFile(path,bytes,error);
}

const std::vector<uint8_t>* DiskCatalog::prodosBlocks() const
{
    for (const auto& v : views_)
        if (const auto* pro = std::get_if<prodosfs::ProDOSDisk>(&v.disk)) return &pro->image();
    return nullptr;
}

bool DiskCatalog::compare(const DiskCatalog& after, std::vector<Difference>& changes, std::string& error) const
{
    if (!opened_ || !after.opened_ || !std::equal(views_.begin(), views_.end(), after.views_.begin(), after.views_.end(),
            [](const View& a, const View& b) { return a.format == b.format; })) {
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
        if (a.aux != b.aux) addReason(filesystem(a) == "ProDOS" ? "Auxiliary type" : "Load address");
        if (a.access != b.access) addReason("Access flags");
        if (a.readable != b.readable) addReason("Readability");
        if (a.size != b.size)
            addReason("Size " + std::to_string(a.size) + " to " + std::to_string(b.size) + " bytes");
        if (reason.empty() && !a.directory && a.readable) {
            if (2ull * a.size > remaining) { error = "File comparison exceeds the read budget"; return false; }
            remaining -= 2ull * a.size;
            std::vector<uint8_t> left, right;
            // One file that cannot be read is a line of the report, not its end.
            const bool readLeft = read(a.path, left, error), readRight = after.read(b.path, right, error);
            const auto first = std::mismatch(left.begin(), left.end(), right.begin(), right.end());
            if (!readLeft || !readRight) {
                if (readLeft != readRight) addReason("Readable in one image only");
            } else if (first.first != left.end() || first.second != right.end())
                addReason("Contents differ at byte " + std::to_string(first.first - left.begin()));
        }
        if (!reason.empty()) result.push_back({Change::Modified, a.path, std::move(reason)});
    }
    changes = std::move(result);
    error.clear();
    return true;
}
}

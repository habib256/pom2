// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskCatalog.h"
#include "A2rFlux.h"
#include "CaptureBlocks.h"
#include "TrackstarImage.h"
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
#include <map>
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
        bool bootFound = false;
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
            auto& f = files.back();
            f.blocks = entry.blocksUsed;
            f.storage = entry.storageType;
            // [B] ProDOS 8 Technical Note #25: storage type $5 is a GS/OS file
            // of two forks, which ProDOS 8 does not open.
            if (f.readable && !f.directory && (f.storage < 1 || f.storage > 3)) {
                f.readable = false;
                f.note = f.storage == 5 ? "A GS/OS file with two forks: ProDOS 8 cannot read it."
                                        : "Not a standard ProDOS file.";
            }
            f.created = entry.createDate;
            f.creationTime = entry.createTime;
            f.modified = entry.modDate;
            f.modificationTime = entry.modTime;
            const auto upper = foldedName(entry.name);
            if (parent.empty() && !bootFound && entry.fileType == 0xff && upper.size() >= 7 &&
                upper.compare(upper.size()-7, 7, ".SYSTEM") == 0) f.boot = bootFound = true;
        }
    }
    return true;
}

// "3/NAME.EXT", and "3-unseen/NAME.EXT" for a file CP/M does not see: it may
// share its name with one it does (CpmDisk::strandedNote).
std::string cpmPath(const cpmfs::FileInfo& file)
{
    return std::to_string(file.user) + (file.stranded ? "-unseen/" : "/") + file.name;
}

constexpr std::size_t kTenSectorDisk = 35 * 10 * 256;
}

bool DiskCatalog::supportsPath(const std::string& path)
{
    auto ext = utf8(fsPath(path).extension());
    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return ext == ".dsk" || ext == ".do" || ext == ".po" || ext == ".hdv" ||
           ext == ".image" || ext == ".2mg" || ext == ".2img" || ext == ".img" ||
           ext == ".nib" || ext == ".nb2" || ext == ".dc" || ext == ".dc42" || ext == ".cpm" || ext == ".d13" || ext == ".woz" ||
           ext == ".moof" || ext == ".a2r" || ext == ".app" ||
           // Archives: ShrinkIt (and its Binary II and GS/OS wrappers), Binary II, AppleSingle, BinSCII.
           ext == ".shk" || ext == ".sdk" || ext == ".bxy" || ext == ".sea" || ext == ".bny" ||
           ext == ".bqy" || ext == ".as" || ext == ".bsc" || ext == ".bsq" ||
           ext == ".zip" || ext == ".gz" || ext == ".7z";
}

bool DiskCatalog::openNested(std::vector<uint8_t> bytes, const std::string& name, std::string& error)
{
    if (!openBytes(std::move(bytes), name, error)) return false;
    // Not a host file's own bytes: nothing here can be written back.
    if (std::exchange(place_, std::nullopt)) readOnly_ = true;
    for (auto& view : views_)
        if (auto* disk = std::get_if<PartitionedDisk>(&view.disk)) disk->home.reset();
    return true;
}

bool DiskCatalog::isAt(const File& partition, const VolumePlace& place) const
{
    const auto* disk = views_.size() == 1 ? std::get_if<PartitionedDisk>(&views_[0].disk) : nullptr;
    return disk && disk->place(partition.ordinal, place.bytes) == place;
}

void DiskCatalog::placeInside(const File& partition, DiskCatalog& inner) const
{
    const auto* disk = views_.size() == 1 ? std::get_if<PartitionedDisk>(&views_[0].disk) : nullptr;
    const auto* blocks = inner.readOnly_ || !inner.proDisk() ? nullptr : inner.prodosBlocks();
    if (disk && blocks) inner.place_ = disk->place(partition.ordinal, blocks->size());
}

std::string DiskCatalog::freeSpace(size_t index) const
{
    if (index >= views_.size() || missing_) return {};   // the free map may be what is missing
    const auto& disk = views_[index].disk;
    if (const auto* pro = std::get_if<prodosfs::ProDOSDisk>(&disk))
        return std::to_string(pro->freeBlocks()) + " blocks free";
    if (const auto* dos = std::get_if<dos33fs::Dos33Disk>(&disk))
        return std::to_string(dos->freeSectors()) + " sectors free";
    if (const auto* cpm = std::get_if<cpmfs::CpmDisk>(&disk)) return std::to_string(cpm->freeBlocks()) + " KB free";
    if (const auto* flat = std::get_if<LegacyCatalog>(&disk); flat && flat->format == "Pascal") {
        const auto room = flat->pascalRoom();
        return std::to_string(room.blocks) + " blocks free" +
               (room.largest < room.blocks ? ", " + std::to_string(room.largest) + " in one piece" : "");
    }
    return {};
}

std::string DiskCatalog::warning() const
{
    std::string said = note_;
    if (missing_)
        said += (said.empty() ? "" : "\n") + std::to_string(missing_) + " of " + std::to_string(sectors_) +
               " sectors could not be read: the files that need one are listed as unreadable.";
    for (const auto& view : views_)
        if (const auto* cpm = std::get_if<cpmfs::CpmDisk>(&view.disk))
            for (const auto& note : {cpm->ambiguityNote(), cpm->strandedNote()})
                if (!note.empty()) said += (said.empty() ? "" : "\n") + std::string("CP/M: ") + note;
    return said;
}

bool DiskCatalog::prodosTyped(const File& file) const
{
    if (!opened_ || file.view >= views_.size()) return false;
    const auto& disk = views_[file.view].disk;
    return std::holds_alternative<prodosfs::ProDOSDisk>(disk) || std::holds_alternative<ArchiveCatalog>(disk);
}

bool DiskCatalog::hierarchical(const File& file) const
{
    return prodosTyped(file);
}

bool DiskCatalog::canOpen(const File& file) const
{
    if (file.directory || !file.readable) return false;
    if (file.disk) return true;
    const auto slash = file.path.find_last_of('/');
    const auto leaf = slash == std::string::npos ? file.path : file.path.substr(slash + 1);
    if (leaf.find('.') != std::string::npos && supportsPath(leaf)) return true;
    // [B] Apple II File Type Notes $E0: $0001 AppleSingle, $0005 DiskCopy,
    // $8000 Binary II, $8002 ShrinkIt.
    if (prodosTyped(file) && file.type == 0xE0 &&
        (file.aux == 0x0001 || file.aux == 0x0005 || file.aux == 0x8000 || file.aux == 0x8002))
        return true;
    return file.size == 143360 || file.size == 116480 || file.size == 819200;
}

bool DiskCatalog::looksLikeContainer(const std::vector<uint8_t>& bytes)
{
    return ArchiveCatalog::looksLikeArchive(bytes);
}

bool DiskCatalog::readForOpening(const File& file, std::vector<uint8_t>& bytes, std::string& name,
                                 std::string& error) const
{
    if (file.directory || !file.readable) { error = "This file cannot be read"; return false; }
    if (!read(file.path, bytes, error)) return false;
    if (!canOpen(file) && !looksLikeContainer(bytes)) {
        error = "This file is not a disk image or an archive";
        return false;
    }
    const auto slash = file.path.find_last_of('/');
    name = slash == std::string::npos ? file.path : file.path.substr(slash + 1);
    // A disk record is in ProDOS block order whatever its name says; a DOS
    // file's name has no extension to go by.
    if (file.disk) name += ".po";
    else if (file.type == 0xE0 && file.aux == 0x0005 && prodosTyped(file)) name += ".dc";
    return true;
}

bool DiskCatalog::open(const std::string& path, std::string& error, const std::atomic<bool>* cancelled)
{
    const auto hostPath = fsPath(path);
    std::error_code ec;
    const bool regular = std::filesystem::is_regular_file(hostPath, ec);
    const auto size = regular ? std::filesystem::file_size(hostPath, ec) : 0;
    // A disk too large to hold in memory is read one partition at a time.
    if (!ec && size > (64u << 20)) {
        PartitionedDisk disk;
        disk.file = path;
        std::ifstream in(hostPath, std::ios::binary);
        std::array<uint8_t, 64> head{};
        auto end = std::uint64_t(size);
        if (in.read(reinterpret_cast<char*>(head.data()), head.size()) && std::equal(head.begin(), head.begin() + 4, "2IMG")) {
            const auto le32 = [&](int at) { return head[at] | head[at+1] << 8 | head[at+2] << 16 | uint32_t(head[at+3]) << 24; };
            disk.offset = le32(0x18);
            if (!(head[0x13] & 0x80)) disk.home = disk.offset;   // [B] 2IMG flags, bit 31: locked
            if (le32(0x1C)) end = std::min<std::uint64_t>(end, disk.offset + le32(0x1C));
        }
        else disk.home = 0;
        if (disk.open(end)) return openPartitions(std::move(disk), path, error, 0, kExpandBudget);
    }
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
    if (cancelled && cancelled->load(std::memory_order_relaxed)) { error = "Cancelled"; return false; }

    return openBytes(std::move(image), path, error);
}

bool DiskCatalog::openBytes(std::vector<uint8_t> image, const std::string& path, std::string& error, int depth,
                            std::size_t budget, const Decoded* decoded)
{
    if (depth > 4) { error = "Archives nested too deep: " + path; return false; }
    DiskCatalog candidate;
    bool ownBytes = depth == 0 && !decoded;   // the host file's, not converted
    auto ext = utf8(fsPath(path).extension());
    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    // A MacBinary wrapper, stripped as the drive's loader does (DiskImage::
    // detectFormat): only when it reveals a disk and the file is not one.
    const auto diskSize = [](std::size_t n) { return n == 143360 || n == 116480 || n == 819200; };
    if (const auto fork = decoded ? 0 : macbinary::dataForkOffset(image.data(), image.size());
        fork && !diskSize(image.size())) {
        const auto length = macbinary::dataForkLength(image.data(), image.size());
        if (length <= image.size() - fork) {
            std::vector<uint8_t> data(image.begin() + static_cast<std::ptrdiff_t>(fork),
                                      image.begin() + static_cast<std::ptrdiff_t>(fork + length));
            // A ShrinkIt archive downloaded on a Mac often keeps its wrapper too.
            if (diskSize(length) || ArchiveCatalog::looksLikeArchive(data)) { image = std::move(data); ownBytes = false; }
        }
    }
    // An archive is tried before the filesystems — but BinSCII (`text`) only
    // after them: its signature is a line of text, and a ProDOS volume whose
    // first file is a BinSCII text was listed as an archive of one file, its
    // catalog hidden and the disk no longer writable (bug hunt 2026-12-19).
    const auto openArchive = [&](bool text) {
        ArchiveCatalog archive;
        if (archive.open(image, path, error, text, budget)) {
            const auto files = std::count_if(archive.members.begin(), archive.members.end(),
                                             [](const ArchiveCatalog::Member& m) { return !m.directory; });
            // A disk archive (.sdk) holding one disk is that disk.
            // One it cannot read is listed as a record instead, to be extracted.
            // The record is copied, as it is listed if it does not open: what
            // the levels below may expand to shrinks by its size.
            // So is a zip, gzip or 7z file of one disk image, by its name.
            const auto found = std::find_if(archive.members.begin(), archive.members.end(),
                                            [](const ArchiveCatalog::Member& m) { return !m.directory; });
            const bool hostArchive = archive.format == "Zip" || archive.format == "Gzip" || archive.format == "7z";
            if (files == 1 && found->readable && found->data.size() < budget &&
                (hostArchive ? supportsPath(found->path) : found->disk && archive.members.size() == 1)) {
                const auto& record = *found;
                if (openBytes(record.data, record.path + (record.disk ? ".po" : ""), error, depth + 1,
                              budget - record.data.size())) {
                    readOnly_ = true;
                    const auto slash = path.find_last_of("/\\");
                    volume_ += " in " + (slash == std::string::npos ? path : path.substr(slash + 1));
                    volume_ += " (" + archive.format + " disk)";
                    return true;
                }
                error.clear();
            }
            std::vector<File> list;
            for (const auto& m : archive.members) {
                File f{m.path, static_cast<uint32_t>(m.data.size()), m.aux, m.type, m.access,
                       m.directory, 0, m.readable};
                f.disk = m.disk;
                f.hostFile = m.hostFile;
                f.note = m.note;
                list.push_back(std::move(f));
            }
            for (auto& f : list) candidate.files_.push_back(std::move(f));
            candidate.volume_ = archive.volume;
            candidate.views_.push_back({archive.format, std::move(archive)});
            {
                auto& view = candidate.views_.back();
                const auto& members = std::get<ArchiveCatalog>(view.disk).members;
                for (std::size_t i = 0; i < members.size(); ++i)
                    if (!members[i].directory) view.byName.try_emplace(members[i].path, i);
            }
            // A directory before a file of its name, so the directory keeps the
            // name its members' paths go through; then each later member of a
            // taken name is numbered and only listed (a read by name reaches
            // the first), as on a disk.
            std::stable_sort(candidate.files_.begin(), candidate.files_.end(), [](const File& a, const File& b) {
                return a.path != b.path ? a.path < b.path : a.directory && !b.directory;
            });
            std::set<std::string> taken;
            std::map<std::string, int> nextSuffix;   // not from 2 each time: quadratic
            for (auto& f : candidate.files_) {
                if (taken.insert(f.path).second) continue;
                const std::string name = f.path;
                int& n = nextSuffix.try_emplace(name, 2).first->second;
                do f.path = name + " (" + std::to_string(n++) + ")"; while (!taken.insert(f.path).second);
                f.readable = false;
            }
            std::sort(candidate.files_.begin(), candidate.files_.end(),
                      [](const File& a, const File& b) { return a.path < b.path; });
            candidate.opened_ = true;
            *this = std::move(candidate);
            error.clear();
            return true;
        }
        return false;
    };
    if (!decoded) {
        if (openArchive(false)) return true;
        if (!error.empty()) return false;
    }
    prodosfs::ImageFile container;
    std::vector<uint8_t> blocks;
    std::vector<bool> present;
    std::string layout;   // what a stock DOS could not read of a nibble or WOZ image
    // Captures and track dumps the drives take through a conversion
    // (ExchangeMedia.h): the WOZ they make is read here.
    if (!decoded && (ext == ".app" || a2r::looksLikeA2r(image))) {
        std::vector<uint8_t> converted;
        std::string note;
        if (!(ext == ".app" ? trackstar::toWoz(image, converted, note, error)
                            : a2r::toWoz(image, converted, note, error))) return false;
        image = std::move(converted);
        ext = ".woz";
    }
    if (decoded) {
        present = decoded->present;
        ext = decoded->ext;
    } else if (ext == ".dc" || ext == ".dc42" || diskcopy42::hasDiskCopy42Header(image)) {
        if (!diskcopy42::unwrap(image, blocks, error)) return false;
        image = std::move(blocks);
        ext = ".po";
        ownBytes = false;
    }
    const bool woz = decoded || ext == ".woz" || (image.size() >= 4 &&
        (std::equal(image.begin(), image.begin()+4, "WOZ1") ||
         std::equal(image.begin(), image.begin()+4, "WOZ2")));
    const bool nibbleContainer = image.size() >= 16 &&
        std::equal(image.begin(), image.begin() + 4, "2IMG") &&
        image[12] == 2 && image[13] == 0 && image[14] == 0 && image[15] == 0;
    const bool nibbleImage = ext == ".nib" || ext == ".nb2" || nibbleContainer;
    const bool capture35 = !decoded && isCapture35(image);
    if (capture35 || (!decoded && (woz || nibbleImage))) {
        std::vector<uint8_t> sectors;
        if (capture35 ? !captureBlocks35(std::move(image), sectors, present, error)
                      : !DiskImage::catalogSectors(std::move(image), path, nibbleImage, sectors, present, error, &layout))
            return false;
        ext = capture35 ? ".po" : ".do";
        if (sectors.size() == kTenSectorDisk) {
            // SSG's and Nibbles Away II's disks hold no directory.
            error = "No readable filesystem in " + path + " (" + layout + ", 10 sectors a track, no catalog)";
            return false;
        }
        if (std::count(present.begin(), present.end(), false)) {
            if (!openIncomplete(std::move(sectors), {present, ext}, path, error)) return false;
            if (!layout.empty()) volume_ += ", " + layout;
            return true;
        }
        image = std::move(sectors);
    }
    // No catalog to look for on these: their sectors, as they are.
    if (!prodosfs::readImageFile(image, ext, container, blocks, error)) return false;
    const bool wrapped = container.kind == prodosfs::ImageFile::Kind::TwoImg;
    if (wrapped) {
        ext = container.twoImgDosOrder ? ".do" : ".po";
        image.assign(container.container.begin()+container.dataOffset,
                     container.container.begin()+container.dataOffset+container.dataLength);
    }
    // Several volumes on one hard disk, which a floppy never is.
    const bool floppy = image.size() <= 163840 || image.size() == 409600 || image.size() == 819200 || image.size() == 1474560;
    if (!decoded && !capture35 && !nibbleImage && !woz && !floppy) {
        PartitionedDisk disk;
        const auto reader = [&](uint64_t at, std::size_t bytes, uint8_t* out) {
            if (at > image.size() || bytes > image.size() - at) return false;
            std::copy_n(image.begin() + std::ptrdiff_t(at), bytes, out);
            return true;
        };
        if (PartitionTable::find(reader, image.size() / 512, disk.table)) {
            if (ownBytes && !container.locked) disk.home = wrapped ? container.dataOffset : 0;
            disk.memory = std::make_shared<const std::vector<uint8_t>>(std::move(image));
            return openPartitions(std::move(disk), path, error, depth, budget);
        }
    }
    // A half of a hybrid disk that does not read leaves the other one, to read only.
    std::string damaged;
    const auto skip = [&](const char* system) {
        damaged += (damaged.empty() ? "" : "\n") + std::string(system) + ": " + error;
        error.clear();
    };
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
        auto& view = candidate.views_.back();
        const auto& entries = std::get<LegacyCatalog>(view.disk).entries;
        for (std::size_t i = 0; i < entries.size(); ++i) view.byName.try_emplace(entries[i].name, i);
    };
    // With sectors missing, openIncomplete compares two of these.
    bool partitions = false;
    {
        prodosfs::ProDOSDisk pro;
        LegacyCatalog pascalVol;
        bool hasPro = pro.open(blocks, error, true), hasPascal = pascalVol.pascalVolume(blocks);
        if (!wrapped && !woz && image.size() == 143360 && (!hasPro || !hasPascal)) {
            const auto alternate = container.kind == prodosfs::ImageFile::Kind::DosOrder ? ".po" : ".do";
            prodosfs::ImageFile other;
            if (prodosfs::readImageFile(image, alternate, other, blocks, error)) {
                if (!hasPro) hasPro = pro.open(blocks, error, true);
                if (!hasPascal) hasPascal = pascalVol.pascalVolume(blocks);
            }
        }
        if (hasPro) {
            std::vector<File> files;
            if (!inventory(pro, files, error)) skip("ProDOS");
            else {
            const bool sos = std::any_of(files.begin(), files.end(), [](const File& f) {
                return f.path == "SOS.KERNEL" && f.type == 0x0c;
            });
            auto label = pro.volumeName() + (sos ? " (Apple /// SOS)" : " (ProDOS)");
            add("ProDOS", label, std::move(pro), std::move(files));
            }
        }
        if (hasPascal) addLegacy(std::move(pascalVol));
        const auto addDos = [&](dos33fs::Dos33Disk dos, const std::string& view, const std::string& system) {
            error.clear();
            const auto entries = dos.list(&error);
            if (!error.empty()) return false;
            std::vector<File> files;
            std::set<std::string> names;
            // A crafted T/S list makes one file 16 MB of holes, and a catalog
            // can repeat it for seconds of work: what is read here is bounded.
            std::size_t readBudget = std::size_t{64} << 20;
            for (const auto& entry : entries) {
                std::vector<uint8_t> raw;
                // A second entry of one name (a title line) is only listed: a
                // read by name reaches the first.
                if (!names.insert(entry.name).second || !readBudget ||
                    !dos.readFile(entry.name, raw, error)) {
                    // DOS catalogs can include display-only entries without a T/S list.
                    files.push_back({entry.name, 0, 0, entry.type,
                                     static_cast<uint8_t>(entry.locked), false, 0, false});
                    continue;
                }
                readBudget -= std::min(readBudget, raw.size());
                uint16_t address = 0;
                const auto payload = dos33fs::Dos33Disk::payload(entry.type, raw, &address);
                files.push_back({entry.name, static_cast<uint32_t>(payload.size()), address,
                                 entry.type, static_cast<uint8_t>(entry.locked)});
                files.back().blocks = static_cast<uint16_t>(entry.sectors);
            }
            auto label = system + " volume " + std::to_string(dos.volume());
            add(view, label, std::move(dos), std::move(files));
            return true;
        };
        dos33fs::Dos33Disk dos;
        if (image.size() == 143360 && dos.open(image, dos33fs::orderForPath("disk"+ext), error)) {
            if (!addDos(std::move(dos), "DOS", "DOS 3.3")) skip("DOS 3.3");
        } else if (image.size() == 35*13*256 && dos.openLegacy(image)) {
            if (!addDos(std::move(dos), "DOS 3.2", "DOS 3.2")) return false;
        } else if (image.size() == 819200) {
            // [D] Casso c57c591, UniDosLayout::TryPair. Both VTOCs must agree
            // with their geometry before offering either half as a DOS volume.
            // [B] AmDOS 3.5 documentation (G. B. Little, 1985; textfiles.com amdos.info):
            // two 400K volumes of 50 tracks, 32 sectors.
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
        // Last of all: nothing else claims the disk.
        if (candidate.views_.empty() && damaged.empty() &&
            dos.openUnusual(image, dos33fs::orderForPath("disk"+ext)) &&
            addDos(std::move(dos), "DOS", "DOS 3.3")) {
            candidate.readOnly_ = true;
            candidate.note_ = "The table of contents of this DOS disk is not a standard one: it is opened to read only.";
        }
        cpmfs::CpmDisk cpm;
        if (image.size() == 143360 && cpm.open(image, cpmfs::orderForPath("disk"+ext), error)) {
            std::vector<File> files;
            for (const auto& e : cpm.list()) {
                files.push_back({cpmPath(e), e.bytes, 0, 0, uint8_t(e.readOnly | (e.system << 1))});
                if (e.stranded)
                    files.back().note = e.overwritten ? "CP/M does not see this file and has written over part of it."
                                                      : "CP/M does not see this file.";
            }
            // An uninitialized track full of zeros also resembles an empty
            // directory; a disk of $E5 throughout is a new CP/M one
            // (FlatVolume::blankCpm).
            if (!files.empty() || ext == ".cpm" ||
                (candidate.views_.empty() && std::all_of(image.begin(), image.end(), [](uint8_t b) { return b == 0xE5; })))
                add("CPM", "CP/M", std::move(cpm), std::move(files));
        }
    }
    LegacyCatalog rdos;
    if (ext == ".po" && image.size() == 143360)
        image = prodosfs::blockOrderToDosOrder(image);
    if (damaged.empty() && image.size() <= 143360 && rdos.rdos(image, present)) addLegacy(std::move(rdos));
    if (candidate.views_.empty() && damaged.empty()) {
        LegacyCatalog special;
        if (special.smallDos(image) || special.gutenberg(image) || special.infocom(image))
            addLegacy(std::move(special));
    }
    if (candidate.views_.empty()) {
        error.clear();
        if (!decoded && openArchive(true)) return true;
        if (!error.empty()) return false;
        if (!damaged.empty()) { error = damaged.substr(damaged.find(": ") + 2); return false; }
        if (!decoded && !wrapped && openOddSize(image, ext, path, error)) return true;
        error = "No readable filesystem in " + path;
        return false;
    }
    if (!damaged.empty()) {
        candidate.readOnly_ = true;
        candidate.note_ = "Another catalog of this disk is damaged, so it is opened to read only. " + damaged;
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
    std::map<std::string, int> nextSuffix;   // not from 2 each time: quadratic
    for (auto& f : files) {
        if (taken.insert(f.path).second) continue;
        const std::string name = f.path;
        int& n = nextSuffix.try_emplace(name, 2).first->second;
        do f.path = name + " (" + std::to_string(n++) + ")"; while (!taken.insert(f.path).second);
        f.readable = false;
    }
    for (size_t i = 0; i < files.size(); ++i) files[i].ordinal = uint32_t(i);
    std::sort(files.begin(), files.end(), byPath);
    if (!layout.empty()) candidate.volume_ += ", " + layout;
    candidate.opened_ = true;
    *this = std::move(candidate);
    error.clear();
    return true;
}

bool DiskCatalog::openPartitions(PartitionedDisk disk, const std::string& path, std::string& error, int depth,
                                 std::size_t budget)
{
    const auto& parts = disk.table.partitions;
    const auto slash = path.find_last_of("/\\");
    const auto leaf = slash == std::string::npos ? path : path.substr(slash + 1);
    const auto suffix = " (" + disk.table.scheme + ")";
    // One volume that opens, as Apple's SCSI card formats a disk: it is the disk.
    if (parts.size() == 1 && parts[0].prodos) {
        std::vector<uint8_t> blocks;
        if (disk.volume(0, blocks, error) && blocks.size() < budget) {
            const auto left = budget - blocks.size();
            const auto place = disk.place(0, blocks.size());
            if (openBytes(std::move(blocks), parts[0].name + ".po", error, depth + 1, left)) {
                volume_ += " in " + leaf + suffix;
                if (place && !readOnly_ && proDisk()) place_ = place;
                else readOnly_ = true;
                return true;
            }
        }
        error.clear();
    }
    DiskCatalog candidate;
    std::map<std::string, std::size_t> byName;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        File f;
        f.path = parts[i].name;
        f.size = uint32_t(std::min<uint64_t>(parts[i].blocks * 512, 0xFFFFFFFFu));
        f.readable = f.disk = parts[i].prodos;
        f.note = parts[i].note;
        f.ordinal = uint32_t(i);
        byName.emplace(f.path, i);
        candidate.files_.push_back(std::move(f));
    }
    candidate.volume_ = leaf + suffix;
    candidate.views_.push_back({"Partitions", std::move(disk), std::move(byName)});
    candidate.readOnly_ = candidate.opened_ = true;
    std::sort(candidate.files_.begin(), candidate.files_.end(),
              [](const File& a, const File& b) { return a.path < b.path; });
    *this = std::move(candidate);
    error.clear();
    return true;
}

// Transfers that lost the end of a disk, or padded it. What is missing is
// handled as unread sectors are (openIncomplete); less than a track in excess
// is dropped, more could be the tracks of a longer disk.
bool DiskCatalog::openOddSize(const std::vector<uint8_t>& image, const std::string& ext, const std::string& path,
                              std::string& error)
{
    if (ext != ".dsk" && ext != ".do" && ext != ".po" && ext != ".img" && ext != ".image" && ext != ".hdv") return false;
    for (const std::size_t full : {std::size_t{143360}, std::size_t{819200}}) {
        // Half a disk at least: DOS keeps its catalog in the middle.
        if (image.size() == full || image.size() <= full / 2 || image.size() >= full + 4096) continue;
        const std::size_t unit = full == 143360 ? 256 : 512;
        auto whole = image;
        whole.resize(full);
        std::vector<bool> present(full / unit);
        for (std::size_t i = 0; i < present.size(); ++i) present[i] = (i + 1) * unit <= image.size();
        const bool blocks = ext == ".po";   // the extension's order first
        for (const char* order : {blocks ? ".po" : ".do", blocks ? ".do" : ".po"}) {
            const Decoded decoded{present, order};
            const bool opened = image.size() < full
                ? openIncomplete(whole, decoded, path, error)
                : openBytes(whole, path, error, 0, kExpandBudget, &decoded);
            if (!opened) continue;
            readOnly_ = true;
            const auto bytes = image.size() < full ? full - image.size() : image.size() - full;
            note_ = "The image is " + std::to_string(bytes) + " bytes too " +
                    (image.size() < full ? "short" : "long") + ": it is opened to read only.";
            return true;
        }
    }
    return false;
}

// A track that was never formatted, or one bad sector, must not hide the rest
// of a disk, and nothing here may show made-up bytes. So the disk is opened
// twice, the missing sectors filled with $00 and with $FF: a catalog that lists
// the same names both times does not depend on them, and neither does a file
// that reads the same.
bool DiskCatalog::openIncomplete(std::vector<uint8_t> image, const Decoded& decoded,
                                 const std::string& path, std::string& error)
{
    const auto& present = decoded.present;
    const std::size_t unitBytes = image.size() / present.size();
    const auto fill = [&](uint8_t value) {
        for (std::size_t unit = 0; unit < present.size(); ++unit)
            if (!present[unit])
                std::fill_n(image.begin() + static_cast<std::ptrdiff_t>(unit * unitBytes), unitBytes, value);
        return image;
    };
    DiskCatalog zeros, ones;
    if (!zeros.openBytes(fill(0x00), path, error, 0, kExpandBudget, &decoded)) return false;
    std::string second;
    if (!ones.openBytes(fill(0xFF), path, second, 0, kExpandBudget, &decoded) ||
        !std::equal(zeros.views_.begin(), zeros.views_.end(), ones.views_.begin(), ones.views_.end(),
                    [](const View& a, const View& b) { return a.format == b.format; }) ||
        !std::equal(zeros.files_.begin(), zeros.files_.end(), ones.files_.begin(), ones.files_.end(),
                    [](const File& a, const File& b) { return a.path == b.path && a.directory == b.directory; })) {
        error = "The catalog of this disk is on a sector that could not be read";
        return false;
    }
    for (std::size_t i = 0; i < zeros.files_.size(); ++i) {
        auto& file = zeros.files_[i];
        const auto& other = ones.files_[i];
        if (file.directory || (!file.readable && !other.readable)) continue;
        std::vector<uint8_t> a, b;
        std::string why;
        if (file.readable && other.readable && file.size == other.size && file.aux == other.aux &&
            zeros.read(file.path, a, why) && ones.read(file.path, b, why) && a == b) continue;
        file.readable = false;
        file.note = "Needs a sector that could not be read.";
    }
    zeros.sectors_ = present.size();
    zeros.missing_ = static_cast<std::size_t>(std::count(present.begin(), present.end(), false));
    *this = std::move(zeros);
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
        const auto found = view->byName.find(name);
        if (found == view->byName.end()) { error = "File not found"; return false; }
        const auto& e = legacy->entries[found->second];
        if (!e.readable) { error = "File extent is invalid or contains unverified sectors"; return false; }
        bytes.assign(legacy->data.begin()+e.offset, legacy->data.begin()+e.offset+e.length);
        error.clear();
        return true;
    }
    if (const auto* archive = std::get_if<ArchiveCatalog>(&view->disk)) {
        const auto found = view->byName.find(name);
        if (found == view->byName.end()) { error = "File not found"; return false; }
        const auto& m = archive->members[found->second];
        if (!m.readable) { error = "This member cannot be read: encrypted, or parts are missing"; return false; }
        bytes = m.data;
        error.clear();
        return true;
    }
    if (const auto* disk = std::get_if<PartitionedDisk>(&view->disk)) {
        const auto found = view->byName.find(name);
        if (found == view->byName.end()) { error = "File not found"; return false; }
        return disk->volume(found->second, bytes, error);
    }
    if (const auto* cpm = std::get_if<cpmfs::CpmDisk>(&view->disk)) {
        for (const auto& e : cpm->list())
            if (cpmPath(e) == name) return cpm->readFile(e.user, e.name, bytes, error, e.stranded);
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
    if (missing_) return nullptr;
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
        if (a.aux != b.aux) addReason(prodosTyped(a) ? "Auxiliary type" : "Load address");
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

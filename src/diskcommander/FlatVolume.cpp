// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "FlatVolume.h"
#include "HostFileTag.h"
#include <algorithm>
#include <ctime>

namespace pom2 {
namespace {
constexpr size_t kPage = 1024;   // a Pascal text page
constexpr uint8_t kDle = 0x10;   // Pascal text: the next byte is 32 + the indentation

std::string upperCase(std::string s)
{
    for (char& c : s) if (c >= 'a' && c <= 'z') c -= 32;
    return s;
}
bool endsWith(const std::string& s, const std::string& tail)
{
    return s.size() > tail.size() && s.compare(s.size()-tail.size(), tail.size(), tail) == 0;
}
// 7-bit, without the bytes that would end or cut a text on either system.
bool plainText(const std::vector<uint8_t>& data)
{
    return std::all_of(data.begin(), data.end(), [](uint8_t c) {
        return c && c < 0x80 && c != 0x1a && c != kDle;
    });
}
// [B] Apple II Pascal 1.3 manual p. IV-16; [D] CiderPress II 3134148d
// FileConv/Code/ApplePascal-notes.md: a 1024-byte header page, then pages of
// whole lines filled up with NULs; 2 KB at least.
bool pascalTextLayout(const std::vector<uint8_t>& data)
{
    return data.size() >= 2*kPage && data.size() % kPage == 0;
}
bool splitCpm(const std::string& path, int& user, std::string& name, bool& unseen)
{
    const auto slash = path.find('/');
    if (slash == std::string::npos) return false;
    std::string area = path.substr(0, slash);
    unseen = endsWith(area, "-unseen");
    if (unseen) area.erase(area.size()-7);
    if (area.empty() || area.size() > 2 || area.find_first_not_of("0123456789") != std::string::npos) return false;
    user = std::stoi(area);
    name = path.substr(slash+1);
    return user <= 15 && !name.empty();
}
// The nearest 8.3 name: what CP/M cannot hold is left out, the rest cut.
bool cpmName(const std::string& leaf, std::string& name)
{
    const auto dot = leaf.rfind('.');
    const auto part = [](const std::string& from, size_t limit) {
        std::string out;
        for (const char c : upperCase(from)) {
            std::string one;
            if (out.size() < limit && cpmfs::CpmDisk::toDirName(std::string(1, c), one)) out += c;
        }
        return out;
    };
    const auto base = part(leaf.substr(0, dot), 8);
    const auto ext = dot == std::string::npos ? std::string() : part(leaf.substr(dot+1), 3);
    name = ext.empty() ? base : base + "." + ext;
    return !base.empty();
}
bool pascalLeaf(const std::string& leaf, const std::string& suffix, std::string& name)
{
    name.clear();
    for (const char c : upperCase(leaf)) {
        std::string one(1, c);
        if (LegacyCatalog::pascalName(one)) name += c;
    }
    if (!suffix.empty() && endsWith(name, suffix)) name.erase(name.size()-suffix.size());
    name = name.substr(0, 15-suffix.size());
    if (name.empty()) return false;
    name += suffix;
    return true;
}
// [B] Apple II Pascal 1.3 manual p. IV-15 (page image): month 0-12, day, year
// 0-99 (100 marks a temporary volume). Fields in that order: also the Apple Pascal
// technical note, Developer CD March 1993 p. 612. [D] That the first field takes the
// low bits (YYYYYYY DDDDD MMMM): CiderPress II 3134148d DiskArc/FS/Pascal-notes.md.
uint16_t pascalToday()
{
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    const bool dated = localtime_s(&local, &now) == 0;
#else
    const bool dated = localtime_r(&now, &local) != nullptr;
#endif
    return dated ? uint16_t((local.tm_year % 100) << 9 | local.tm_mday << 4 | (local.tm_mon+1)) : 0;
}
}

bool textToPascal(const std::vector<uint8_t>& text, std::vector<uint8_t>& out, std::string& error)
{
    out.assign(kPage, 0);
    size_t used = 0;   // of the current page
    std::vector<uint8_t> line;
    const auto flush = [&] {
        line.push_back('\r');
        if (line.size() > kPage) { error = "A line is too long for Pascal text (1023 characters)"; return false; }
        if (used + line.size() > kPage) { out.resize(out.size() + kPage - used, 0); used = 0; }
        out.insert(out.end(), line.begin(), line.end());
        used += line.size();
        line.clear();
        return true;
    };
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\r' && text[i] != '\n') { line.push_back(text[i]); continue; }
        if (text[i] == '\r' && i+1 < text.size() && text[i+1] == '\n') ++i;
        if (!flush()) return false;
    }
    if ((!line.empty() || out.size() == kPage) && !flush()) return false;
    out.resize((out.size() + kPage-1) / kPage * kPage, 0);
    return true;
}

std::vector<uint8_t> textFromPascal(const std::vector<uint8_t>& file)
{
    std::vector<uint8_t> out;
    for (size_t i = kPage; i < file.size(); ++i) {
        if (!file[i]) continue;
        if (file[i] == kDle && i+1 < file.size()) {
            const uint8_t n = file[++i];
            if (n > 32) out.insert(out.end(), size_t(n-32), ' ');
        } else out.push_back(file[i] == '\r' ? uint8_t('\n') : file[i]);
    }
    return out;
}

std::string FlatVolume::refusal(const cpmfs::CpmDisk& disk) { return disk.ambiguityNote(); }

std::string FlatVolume::refusal(const LegacyCatalog& disk)
{
    if (disk.format != "Pascal") return disk.format + " disks are read only";
    for (const auto& e : disk.entries)
        if (!e.readable) return "The Pascal directory has a damaged entry";
    return {};
}

std::vector<uint8_t> FlatVolume::blocks() const
{
    if (const auto* disk = std::get_if<cpmfs::CpmDisk>(&disk_))
        return disk->imageInOrder(cpmfs::SectorOrder::Prodos);
    return std::get<LegacyCatalog>(disk_).data;
}

std::optional<cpmfs::SectorOrder> FlatVolume::order() const
{
    if (const auto* disk = std::get_if<cpmfs::CpmDisk>(&disk_)) return disk->order();
    return std::nullopt;
}

bool FlatVolume::reopens() const
{
    const auto* disk = std::get_if<cpmfs::CpmDisk>(&disk_);
    if (!disk) return true;
    cpmfs::CpmDisk again;
    std::string ignored;
    return again.open(disk->image(), disk->namedOrder(), ignored) && !again.orderAmbiguous() &&
           again.order() == disk->order();
}

bool FlatVolume::empty() const
{
    if (const auto* disk = std::get_if<cpmfs::CpmDisk>(&disk_)) return disk->list().empty();
    return std::get<LegacyCatalog>(disk_).entries.empty();
}

std::string FlatVolume::room() const
{
    if (const auto* disk = std::get_if<cpmfs::CpmDisk>(&disk_))
        return std::to_string(disk->freeBlocks()) + " KB free. Text files become CP/M text (CR LF, ^Z), "
               "names are shortened to 8.3.";
    const auto room = std::get<LegacyCatalog>(disk_).pascalRoom();
    return std::to_string(room.blocks) + " blocks free, " + std::to_string(room.largest) +
           " in one piece (a Pascal file needs one piece), " + std::to_string(room.entries) +
           " more files at most. Text files become Pascal .TEXT files.";
}

bool FlatVolume::krunch(std::string& error)
{
    auto* disk = std::get_if<LegacyCatalog>(&disk_);
    if (!disk) { error = "Only a Pascal disk needs it: CP/M files take any free block"; return false; }
    const auto room = disk->pascalRoom();
    if (room.blocks == room.largest) { error = "The free blocks are already in one piece"; return false; }
    return disk->krunchPascal(error);
}

// A CP/M directory entry that starts with $E5 is free (CpmDiskFs.h), and a disk
// that is $E5 throughout reads the same in every sector order.
std::vector<uint8_t> FlatVolume::blankCpm() { return std::vector<uint8_t>(cpmfs::kImageBytes, 0xE5); }

std::vector<uint8_t> FlatVolume::blankPascal(unsigned blocks, const std::string& name, std::string& error)
{
    return LegacyCatalog::blankPascal(blocks, name, pascalToday(), error);
}

bool FlatVolume::place(Source source, std::vector<uint8_t>& data, std::string& path, uint8_t& kind,
                       std::string& error) const
{
    if (source.host) {
        uint8_t type = 0;
        uint16_t aux = 0;
        if (stripHostFileTag(source.leaf, type, aux)) source.prodosType = type;
    }
    const bool laidOut = pascalTextLayout(data);
    // Text by what the source says, and only when the bytes agree: a
    // random-access or high-bit text file is stored as it is.
    bool text = false;
    if (source.cpm) {
        if (cpmfs::extensionMeansText(source.leaf) && !cpm()) {
            auto lines = cpmfs::CpmDisk::textFromCpm(data);
            text = plainText(lines);
            if (text) data = std::move(lines);
        }
    } else if (source.pascalKind == LegacyCatalog::kPascalText || source.prodosType == 3) {
        // [B] ProDOS 8 Technical Reference, Table B-1 (prodos8.com
        // transcription): $03 is "Pascal text file", an Apple III (SOS) type.
        if (cpm() && laidOut) {
            auto lines = textFromPascal(data);
            text = plainText(lines);
            if (text) data = std::move(lines);
        }
    } else if (source.prodosType >= 0) text = source.prodosType == 4 && plainText(data);
    else if (source.pascalKind < 0) {
        bool named = false;
        (void)cpmfs::cpmNameFromHost(source.leaf, named);
        named = named || endsWith(upperCase(source.leaf), ".TEXT");
        text = named && plainText(data);
    }

    kind = 0;
    std::string name;
    if (cpm()) {
        std::string leaf = source.leaf;
        if (source.host) { bool ignored; leaf = cpmfs::cpmNameFromHost(leaf, ignored); }
        if (endsWith(upperCase(leaf), ".TEXT")) leaf.replace(leaf.size()-4, 4, "TXT");
        if (text) data = cpmfs::CpmDisk::textToCpm(data);
        if (!cpmName(leaf, name)) { error = "No CP/M name can be made of " + source.leaf; return false; }
        path = std::to_string(source.user) + "/" + name;
        return true;
    }

    const auto upper = upperCase(source.leaf);
    std::string leaf = source.leaf, suffix;
    if (source.pascalKind >= 0) kind = uint8_t(source.pascalKind);
    else if (text) {
        std::vector<uint8_t> pages;
        if (!textToPascal(data, pages, error)) { error = source.leaf + ": " + error; return false; }
        data = std::move(pages);
        kind = LegacyCatalog::kPascalText;
        suffix = ".TEXT";
        if (endsWith(upper, ".TXT")) leaf.erase(leaf.size()-4);
    } else if (laidOut && (source.prodosType == 3 || endsWith(upper, ".TEXT"))) {
        kind = LegacyCatalog::kPascalText;
        suffix = ".TEXT";
    } else if (data.size() % 512 == 0 && (source.prodosType == 2 || endsWith(upper, ".CODE"))) {
        kind = LegacyCatalog::kPascalCode;
        suffix = ".CODE";
    } else kind = LegacyCatalog::kPascalData;
    if (data.empty()) { error = source.leaf + ": Pascal cannot store an empty file"; return false; }
    if (source.pascalKind >= 0 && LegacyCatalog::pascalNameKept(leaf)) {
        auto typed = leaf;
        path = LegacyCatalog::pascalName(typed) ? typed : leaf;
        return true;
    }
    if (!pascalLeaf(leaf, suffix, path)) { error = "No Pascal name can be made of " + source.leaf; return false; }
    return true;
}

bool FlatVolume::write(const std::string& path, uint8_t kind, const std::vector<uint8_t>& data,
                       std::string& error)
{
    std::vector<uint8_t> check;
    if (auto* disk = std::get_if<cpmfs::CpmDisk>(&disk_)) {
        int user = 0;
        std::string name;
        bool unseen = false;
        if (!splitCpm(path, user, name, unseen) || unseen) { error = "Invalid CP/M path: " + path; return false; }
        auto edited = *disk;
        if (!edited.writeFile(user, name, data, error) || !edited.readFile(user, name, check, error)) return false;
        // CP/M keeps whole 128-byte records: the rest of the last one is ^Z.
        if (check.size() != (data.size()+127)/128*128 || !std::equal(data.begin(), data.end(), check.begin()) ||
            !std::all_of(check.begin()+std::ptrdiff_t(data.size()), check.end(), [](uint8_t c) { return c == 0x1a; })) {
            error = "Verification failed: " + path;
            return false;
        }
        *disk = std::move(edited);
        return true;
    }
    return std::get<LegacyCatalog>(disk_).writePascal(path, kind, data, true, pascalToday(), error);
}

bool FlatVolume::setAccess(const std::string& path, uint8_t access, std::string& error)
{
    auto* disk = std::get_if<cpmfs::CpmDisk>(&disk_);
    if (!disk || !access) return true;
    int user = 0;
    std::string name;
    bool unseen = false;
    if (!splitCpm(path, user, name, unseen) || unseen) { error = "Invalid CP/M path: " + path; return false; }
    return disk->setAttributes(user, name, access & 1, access & 2, error);
}

bool FlatVolume::remove(const std::string& path, std::string& error)
{
    if (auto* disk = std::get_if<cpmfs::CpmDisk>(&disk_)) {
        int user = 0;
        std::string name;
        bool unseen = false;
        if (!splitCpm(path, user, name, unseen)) { error = "Invalid CP/M path: " + path; return false; }
        return disk->removeFile(user, name, error, unseen);
    }
    return std::get<LegacyCatalog>(disk_).removePascal(path, error);
}

bool FlatVolume::rename(const std::string& path, const std::string& name, std::string& error)
{
    if (auto* disk = std::get_if<cpmfs::CpmDisk>(&disk_)) {
        int user = 0, newUser = 0;
        std::string from, to = name;
        bool unseen = false, newUnseen = false;
        if (!splitCpm(path, user, from, unseen)) { error = "Invalid CP/M path: " + path; return false; }
        if (unseen) { error = "CP/M does not see this file: copy it to the host, then back"; return false; }
        newUser = user;
        if (name.find('/') != std::string::npos && (!splitCpm(name, newUser, to, newUnseen) || newUnseen)) {
            error = "Write USER/NAME.EXT, user 0-15";
            return false;
        }
        return disk->renameFile(user, from, newUser, to, error);
    }
    return std::get<LegacyCatalog>(disk_).renamePascal(path, name, error);
}

}

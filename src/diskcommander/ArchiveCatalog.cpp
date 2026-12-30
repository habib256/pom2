// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "ArchiveCatalog.h"

#include "AppleSingle.h"
#include "BinSCII.h"
#include "BinaryII.h"
#include "HostFileTag.h"
#include "NuFxArchive.h"
#include "SevenZipArchive.h"
#include "ZipMember.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace pom2 {
namespace {

std::string leafName(const std::string& name)
{
    const auto slash = name.find_last_of("/\\");
    return slash == std::string::npos ? name : name.substr(slash + 1);
}

// [B] Unicode's mapping of Mac OS Roman, VENDORS/APPLE/ROMAN.TXT (read
// 2026-12-18), bytes $80-$FF; $DB is the CURRENCY SIGN of the Mac OS before
// 8.5 (the note in that file), which is what GS/OS and the Macs of the Apple
// II years wrote.
constexpr uint16_t kMacRoman[128] = {
    0x00C4, 0x00C5, 0x00C7, 0x00C9, 0x00D1, 0x00D6, 0x00DC, 0x00E1,
    0x00E0, 0x00E2, 0x00E4, 0x00E3, 0x00E5, 0x00E7, 0x00E9, 0x00E8,
    0x00EA, 0x00EB, 0x00ED, 0x00EC, 0x00EE, 0x00EF, 0x00F1, 0x00F3,
    0x00F2, 0x00F4, 0x00F6, 0x00F5, 0x00FA, 0x00F9, 0x00FB, 0x00FC,
    0x2020, 0x00B0, 0x00A2, 0x00A3, 0x00A7, 0x2022, 0x00B6, 0x00DF,
    0x00AE, 0x00A9, 0x2122, 0x00B4, 0x00A8, 0x2260, 0x00C6, 0x00D8,
    0x221E, 0x00B1, 0x2264, 0x2265, 0x00A5, 0x00B5, 0x2202, 0x2211,
    0x220F, 0x03C0, 0x222B, 0x00AA, 0x00BA, 0x03A9, 0x00E6, 0x00F8,
    0x00BF, 0x00A1, 0x00AC, 0x221A, 0x0192, 0x2248, 0x2206, 0x00AB,
    0x00BB, 0x2026, 0x00A0, 0x00C0, 0x00C3, 0x00D5, 0x0152, 0x0153,
    0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0x00F7, 0x25CA,
    0x00FF, 0x0178, 0x2044, 0x00A4, 0x2039, 0x203A, 0xFB01, 0xFB02,
    0x2021, 0x00B7, 0x201A, 0x201E, 0x2030, 0x00C2, 0x00CA, 0x00C1,
    0x00CB, 0x00C8, 0x00CD, 0x00CE, 0x00CF, 0x00CC, 0x00D3, 0x00D4,
    0xF8FF, 0x00D2, 0x00DA, 0x00DB, 0x00D9, 0x0131, 0x02C6, 0x02DC,
    0x00AF, 0x02D8, 0x02D9, 0x02DA, 0x00B8, 0x02DD, 0x02DB, 0x02C7,
};

void appendUtf8(std::string& out, unsigned code)
{
    if (code < 0x80) {
        out.push_back(static_cast<char>(code));
    } else if (code < 0x800) {
        out.push_back(static_cast<char>(0xC0 | code >> 6));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xE0 | code >> 12));
        out.push_back(static_cast<char>(0x80 | (code >> 6 & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
}

// UTF-8 by its lead and continuation bytes (overlong 3- and 4-byte forms and
// surrogates are not refused), with at least one byte past ASCII: a name some Mac tool
// already wrote in UTF-8 (as in CiderPress II's TestData/as/badmac-utf8name.as
// @ 3134148d — though that file is byte-swapped, `00 16 05 00`, and POM2 does
// not open it).
bool isUtf8(const std::string& s)
{
    bool wide = false;
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const std::size_t n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        if (!n || (n == 2 && c < 0xC2) || i + n > s.size()) return false;
        for (std::size_t k = 1; k < n; ++k)
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
        wide |= n > 1;
        i += n;
    }
    return wide;
}

// One name the archive wrote, as UTF-8: bytes past ASCII are Mac OS Roman
// when `macRoman` (GS/OS and Mac names, in ShrinkIt and AppleSingle), else
// unknown and shown as '?'. Control characters are shown as '?' too, except
// in a name that is already valid UTF-8, which is returned as it is.
std::string guestText(const std::string& raw, bool macRoman)
{
    if (isUtf8(raw)) return raw;
    std::string out;
    for (char ch : raw) {
        const auto c = static_cast<unsigned char>(ch);
        if (c >= 0x80) {
            if (macRoman) appendUtf8(out, kMacRoman[c - 0x80]);
            else out.push_back('?');
        } else {
            out.push_back(c < ' ' || c == 0x7F ? '?' : ch);
        }
    }
    return out;
}

// A path the archive wrote, made safe to show and to look up: no empty or
// dot component, no leading slash.
std::string cleanPath(const std::string& path, bool macRoman = false)
{
    std::string out, part;
    const auto flush = [&] {
        if (!part.empty() && part != "." && part != "..") out += (out.empty() ? "" : "/") + guestText(part, macRoman);
        part.clear();
    };
    for (char c : path) {
        if (c == '/') flush();
        else part.push_back(c);
    }
    flush();
    return out;
}

// The directories a path names but the archive never listed. False when
// the catalog would pass 65 536 entries or a path 1024 bytes, the bounds of
// the ProDOS side: each record can imply a directory per slash.
bool addImpliedDirectories(std::vector<ArchiveCatalog::Member>& members)
{
    constexpr std::size_t kMaxEntries = 65536, kMaxPath = 1024;
    std::set<std::string> directories;
    for (const auto& m : members)
        if (m.directory) directories.insert(m.path);
    std::vector<ArchiveCatalog::Member> added;
    for (const auto& m : members) {
        if (m.path.size() > kMaxPath) return false;
        for (auto slash = m.path.find('/'); slash != std::string::npos; slash = m.path.find('/', slash + 1)) {
            const auto parent = m.path.substr(0, slash);
            if (directories.insert(parent).second) {
                if (members.size() + added.size() >= kMaxEntries) return false;
                ArchiveCatalog::Member dir;
                dir.path = parent;
                dir.type = 0x0F;
                dir.directory = true;
                added.push_back(std::move(dir));
            }
        }
    }
    for (auto& d : added) members.push_back(std::move(d));
    return members.size() <= kMaxEntries;
}

// [B] PKWARE APPNOTE 6.3.x § 4.3.7, local file header; RFC 1952 § 2.3.1, with
// deflate, the only method defined.
bool looksLikeZip(const std::vector<uint8_t>& b)
{
    return b.size() > 30 && b[0] == 'P' && b[1] == 'K' && b[2] == 3 && b[3] == 4;
}
bool looksLikeGzip(const std::vector<uint8_t>& b)
{
    return b.size() > 18 && b[0] == 0x1F && b[1] == 0x8B && b[2] == 8;
}

// A host file's type: its NAME#TTAAAA tag (HostFileTag.h), else text by its
// extension, else binary.
void hostType(ArchiveCatalog::Member& m)
{
    m.access = 0xE3;   // unlocked, as a file of a host folder: 0 forbids even reading it
    m.hostFile = true;
    m.type = 0x06;
    if (stripHostFileTag(m.path, m.type, m.aux) || m.path.size() < 4) return;
    auto ext = m.path.substr(m.path.size() - 4);
    for (char& c : ext) c = char(std::toupper(static_cast<unsigned char>(c)));
    if (ext == ".TXT") m.type = 0x04;
}

bool zipMembers(const std::vector<uint8_t>& bytes, std::vector<ArchiveCatalog::Member>& members,
                std::string& error, std::size_t budget)
{
    std::vector<ZipEntry> entries;
    if (!listZipEntries(bytes, entries, error)) return false;
    for (const auto& e : entries) {
        // What macOS adds beside each file: not part of what was archived.
        if (e.name.rfind("__MACOSX/", 0) == 0 || leafName(e.name) == ".DS_Store") continue;
        ArchiveCatalog::Member m;
        m.path = cleanPath(e.name);
        if (m.path.empty()) m.path = "(no name)";
        if (!e.name.empty() && e.name.back() == '/') {
            m.type = 0x0F;
            m.directory = true;
        } else {
            hostType(m);
            std::string why;
            // One member that cannot be read does not hide the others.
            if (e.uncompressedSize > budget) why = "too large with the files before it";
            else {
                readZipEntry(bytes, e, m.data, why, budget);
                // A failed inflate cost its declared size: charged, or each of
                // 65 535 members could ask for the whole budget again.
                budget -= std::min<std::size_t>(budget, e.uncompressedSize);
            }
            m.readable = why.empty();
            if (!m.readable) { m.data.clear(); m.note = "Listed only: " + why + "."; }
        }
        members.push_back(std::move(m));
    }
    return true;
}

// Said, never dropped in silence (as HostFileImport.cpp and ExchangeMedia.cpp do).
constexpr const char* kForkLeftOut = "Its resource fork is left out: only the data fork is read.";

// A solid block is decoded whole, once for the members read one after the other.
bool sevenZipMembers(const std::vector<uint8_t>& bytes, std::vector<ArchiveCatalog::Member>& members,
                     std::string& error, std::size_t budget)
{
    SevenZipArchive archive;
    if (!archive.open(bytes, error, budget)) return false;
    for (std::size_t i = 0; i < archive.entries().size(); ++i) {
        const auto& e = archive.entries()[i];
        if (e.name.rfind("__MACOSX/", 0) == 0 || leafName(e.name) == ".DS_Store") continue;
        ArchiveCatalog::Member m;
        m.path = cleanPath(e.name);
        if (m.path.empty()) m.path = "(no name)";
        m.directory = e.directory;
        if (m.directory) m.type = 0x0F;
        else {
            hostType(m);
            std::string why;
            if (e.size > budget) why = "too large with the files before it";
            else m.readable = archive.extract(i, m.data, why, budget);
            if (!why.empty() || !m.readable) {
                m.readable = false;
                m.data.clear();
                m.note = "Listed only: " + why + ".";
            }
            budget -= std::min(budget, m.data.size());
        }
        members.push_back(std::move(m));
    }
    return true;
}

} // namespace

bool ArchiveCatalog::looksLikeArchive(const std::vector<uint8_t>& bytes)
{
    return looksLikeZip(bytes) || looksLikeGzip(bytes) || isSevenZip(bytes) || nufx::looksLikeNuFx(bytes) || binary2::looksLikeBinaryII(bytes.data(), bytes.size()) ||
           applesingle::looksLikeAppleSingle(bytes.data(), bytes.size()) || binscii::looksLikeBinSCII(bytes);
}

bool ArchiveCatalog::open(const std::vector<uint8_t>& bytes, const std::string& name, std::string& error,
                          bool text, std::size_t maxBytes)
{
    error.clear();
    ArchiveCatalog result;
    const std::string leaf = leafName(name);
    if (nufx::looksLikeNuFx(bytes)) {
        std::vector<nufx::Record> records;
        if (!nufx::readArchive(bytes, records, error, maxBytes)) {
            error = "ShrinkIt archive: " + error;
            return false;
        }
        result.format = "ShrinkIt";
        for (auto& r : records) {
            Member m;
            // [D] NuFX Addendum (A. McFadden, unofficial): names are Mac OS Roman, and
            // GS/ShrinkIt 1.1 stores a zero-byte file as a name with no data thread.
            m.path = cleanPath(r.path, true);
            if (m.path.empty()) m.path = r.isDisk ? "DISK" : "(no name)";
            m.type = static_cast<uint8_t>(r.fileType);
            m.aux = static_cast<uint16_t>(r.auxType);
            m.access = static_cast<uint8_t>(r.access);
            m.directory = r.isDirectory;
            m.disk = r.isDisk;
            if (r.hasResourceFork) m.note = kForkLeftOut;
            m.data = std::move(r.data);
            result.members.push_back(std::move(m));
        }
    } else if (binary2::looksLikeBinaryII(bytes.data(), bytes.size())) {
        std::vector<binary2::Entry> entries;
        if (!binary2::readArchive(bytes, entries, error, maxBytes)) {
            error = "Binary II archive: " + error;
            return false;
        }
        result.format = "Binary II";
        for (auto& e : entries) {
            Member m;
            m.path = cleanPath(e.path);
            if (m.path.empty()) m.path = "(no name)";
            m.type = e.fileType;
            m.aux = static_cast<uint16_t>(e.auxType);
            m.access = e.access;
            m.directory = e.isDirectory;
            m.readable = !e.encrypted;
            if (e.encrypted) m.note = "Encrypted: listed only.";
            else if (e.squeezed)
                m.note = "Squeezed as " + guestText(e.storedName, false) + "; shown expanded." +
                         (e.checksumDiffers ? " Its checksum differs: the bytes may be damaged." : "");
            else if (e.compressedUnknown) m.note = "Flagged compressed in a form POM2 does not read: shown as stored.";
            if (e.sparse)
                m.note += std::string(m.note.empty() ? "" : " ") +
                          "Flagged sparse: the file must be unpacked, which POM2 does not do.";
            if (!e.encrypted) m.data = std::move(e.data);
            result.members.push_back(std::move(m));
        }
    } else if (applesingle::looksLikeAppleSingle(bytes.data(), bytes.size())) {
        applesingle::File file;
        if (!applesingle::decode(bytes, file, error)) {
            error = "AppleSingle file: " + error;
            return false;
        }
        result.format = "AppleSingle";
        Member m;
        // One file, never a path: an HFS name may hold a slash.
        std::string realName = file.realName;
        for (char& c : realName) if (c == '/') c = '_';
        m.path = cleanPath(realName, true);
        if (m.path.empty()) {
            m.path = leaf;
            const auto dot = m.path.rfind('.');
            if (dot != std::string::npos && dot > 0) m.path.resize(dot);
        }
        if (m.path.empty()) m.path = "(no name)";
        m.type = static_cast<uint8_t>(file.fileType);
        m.aux = static_cast<uint16_t>(file.auxType);
        m.access = static_cast<uint8_t>(file.access);
        if (!file.resource.empty()) m.note = kForkLeftOut;
        m.data = std::move(file.data);
        result.members.push_back(std::move(m));
    } else if (text && binscii::looksLikeBinSCII(bytes)) {
        std::vector<binscii::File> files;
        if (!binscii::decode(bytes, files, error, maxBytes)) {
            error = "BinSCII text: " + error;
            return false;
        }
        result.format = "BinSCII";
        for (auto& f : files) {
            Member m;
            m.path = cleanPath(f.name);
            // A file still missing segments is listed, and says how many it has.
            if (f.present < f.segments)
                m.path += " (" + std::to_string(f.present) + " of " + std::to_string(f.segments) + " parts)";
            else if (!f.dataCrcMatches)
                m.note = "A segment fails its data CRC: the bytes may be damaged.";
            m.type = f.fileType;
            m.aux = f.auxType;
            m.access = f.access;
            m.readable = f.present == f.segments;
            m.data = std::move(f.data);
            result.members.push_back(std::move(m));
        }
    } else if (looksLikeZip(bytes)) {
        if (!zipMembers(bytes, result.members, error, maxBytes)) {
            error = "Zip archive: " + error;
            return false;
        }
        result.format = "Zip";
    } else if (isSevenZip(bytes)) {
        if (!sevenZipMembers(bytes, result.members, error, maxBytes)) {
            error = "7z archive: " + error;
            return false;
        }
        result.format = "7z";
    } else if (looksLikeGzip(bytes)) {
        Member m;
        std::string inner;
        if (!gunzip(bytes, m.data, error, maxBytes, &inner)) {
            error = "Gzip file: " + error;
            return false;
        }
        result.format = "Gzip";
        // The name it was compressed under, else the file's without ".gz".
        m.path = cleanPath(leafName(inner));
        if (m.path.empty()) {
            m.path = leaf;
            const auto dot = m.path.rfind('.');
            if (dot != std::string::npos && dot > 0) m.path.resize(dot);
        }
        if (m.path.empty()) m.path = "(no name)";
        hostType(m);
        result.members.push_back(std::move(m));
    } else {
        return false;
    }
    if (!addImpliedDirectories(result.members)) {
        error = "Invalid or oversized archive catalog";
        return false;
    }
    const auto records = std::count_if(result.members.begin(), result.members.end(),
                                       [](const Member& m) { return !m.directory; });
    result.volume = (leaf.empty() ? std::string("Archive") : leaf) + " (" + result.format + ", " +
                    std::to_string(records) + (records == 1 ? " file)" : " files)");
    *this = std::move(result);
    return true;
}

} // namespace pom2

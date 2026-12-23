// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// pom2_disk — make, inspect and repair 5.25" disk IMAGES. The file-system
// tools (pom2_dos33, pom2_prodos, pom2_cpm) work inside a disk; this one
// works on the disk itself.
//
//   pom2_disk new GAME.dsk --dos33                a formatted, empty DOS 3.3 disk
//   pom2_disk new DATA.po --prodos --name DATA    a formatted, empty ProDOS volume
//   pom2_disk new BIG.hdv --prodos --blocks 65535 …of any size up to 32 MB
//   pom2_disk new RAW.dsk --unformatted           zeros: INIT it in the machine
//   pom2_disk boot DEMO.dsk demo.bin --load 6000  a disk that boots your binary
//   pom2_disk info IMAGE.woz                      what a WOZ says of itself
//   pom2_disk recover BAD.woz GOOD.woz            a healthy copy + what was lost
//   pom2_disk inspect IMAGE                       the files of a volume or archive
//   pom2_disk compare BEFORE AFTER                which files differ
//   pom2_disk extract IMAGE FILE OUTPUT           one file to a new host file
//   pom2_disk import-trackstar IN.app OUT.woz     Trackstar records to WOZ
//
// NOTHING HERE IS APPLE'S. A "new" disk carries no DOS and no ProDOS — POM2
// ships neither — so it is a DATA disk: boot your system disk, then use this
// one. Booting it by mistake prints a line saying so (DiskBuilder.h). `boot`
// is the way to a disk that starts by itself: a 128-byte loader of our own
// and your code, no operating system at all.
//
// The container follows the file name, as everywhere in POM2: .dsk / .do are
// DOS-ordered sectors, .po is ProDOS-ordered, .woz is a bit-cell image (made
// by POM2's own writer), .nib a raw nibble dump. `new`, `boot` and `recover` never
// replace an existing file unless --force says so; `extract` and
// `import-trackstar` never replace one at all. `inspect`, `compare` and
// `extract` read the image through the Disk Commander's catalog
// (DiskCatalog.h) and never write it.
//
// Exit codes: 0 done · 1 refused or failed · 2 (`recover` and `info` only)
// done, and the image has tracks that do not verify or were lost.

#include "AtomicFileReplace.h"
#include "DiskBuilder.h"
#include "diskcommander/DiskCatalog.h"
#include "DiskImage.h"
#include "GuestNameText.h"
#include "HostToolFiles.h"
#include "TrackstarImage.h"
#include "ProDOSDiskFs.h"
#include "WozCompat.h"
#include "WozRecover.h"
#include "Utf8Path.h"
#include "Utf8Args.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

void usage()
{
    std::fprintf(stderr,
        "Usage: pom2_disk COMMAND ...\n"
        "\n"
        "  new IMAGE --dos33 [--volume N]          formatted, empty DOS 3.3 data disk\n"
        "  new IMAGE --prodos [--name NAME] [--blocks N]\n"
        "                                          formatted, empty ProDOS volume\n"
        "                                          (280 blocks = 140 KB by default;\n"
        "                                          1600 = 800 KB; up to 65535)\n"
        "  new IMAGE --unformatted                 never formatted: INIT it yourself\n"
        "  boot IMAGE BINARY [--load ADDR] [--entry ADDR]\n"
        "                                          a disk that boots BINARY with no\n"
        "                                          operating system. ADDR is hex,\n"
        "                                          $0900..$BFFF; load defaults to\n"
        "                                          0900, entry to the load address\n"
        "  inspect IMAGE                           list files and directories on a readable volume\n"
        "                                          (or in a ShrinkIt, Binary II, AppleSingle or BinSCII archive)\n"
        "  compare BEFORE AFTER                    compare files on two images\n"
        "  extract IMAGE FILE OUTPUT               extract a file to a new host file\n"
        "  import-trackstar IN.app OUT.woz [--recover-unanalysed]\n"
        "                                          convert Trackstar nibble records to WOZ\n"
        "  info IMAGE.woz                          what a WOZ says of itself, and\n"
        "                                          which sectors verify\n"
        "  recover DAMAGED.woz HEALTHY.woz         repair the container, keep every\n"
        "                                          readable track bit for bit, report\n"
        "                                          what does not verify\n"
        "\n"
        "  --force                                 new/boot/recover: replace IMAGE\n"
        "\n"
        "The container follows the name: .dsk .do (DOS order), .po (ProDOS order),\n"
        ".woz or .nib. For a ProDOS block image, new also accepts .hdv.\n"
        "For volumes other than 280 blocks, use .po or .hdv. A new disk\n"
        "is a data disk. `boot` makes the one kind that starts by itself.\n"
        "\n"
        "Exit: 0 done, 1 refused or failed, 2 done but the image has tracks that\n"
        "do not verify or were lost (info, recover).\n");
}

std::string lowerExtension(const std::string& path)
{
    std::string ext = pom2::utf8(pom2::fsPath(path).extension());
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

bool sameHostFile(const std::string& a, const std::string& b)
{
    const auto left = pom2::fsPath(a), right = pom2::fsPath(b);
    std::error_code ec;
    return left == right || fs::equivalent(left, right, ec);
}

/// Write `bytes` to `path` through the durable temp + rename every POM2
/// write-back uses. Refuses an existing file unless `force`.
bool writeImage(const std::string& path, const std::vector<uint8_t>& bytes, bool force)
{
    std::error_code ec;
    const fs::path target(pom2::fsPath(path));
    const fs::path tmp = pom2::tempSiblingPath(target);
    if (!pom2::prepareTempPath(tmp, ec)) {
        std::fprintf(stderr, "%s: %s\n", pom2::utf8(tmp).c_str(), ec.message().c_str());
        return false;
    }
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
        f.close();
        if (!f) {
            fs::remove(tmp, ec);
            std::fprintf(stderr, "%s: write failed\n", pom2::utf8(tmp).c_str());
            return false;
        }
    }
    const bool published = force ? pom2::replaceMediaFileAtomic(tmp, target, ec)
                                 : pom2::publishNewFileAtomic(tmp, target, ec);
    if (!published) {
        std::error_code ignored;
        fs::remove(tmp, ignored);
        if (!force && (ec == std::errc::file_exists ||
                       fs::exists(fs::symlink_status(target, ignored)))) {
            std::fprintf(stderr, "%s already exists (--force to replace it)\n", path.c_str());
        } else {
            std::fprintf(stderr, "%s: %s\n", path.c_str(), ec.message().c_str());
        }
        return false;
    }
    return true;
}

/// A DOS-ordered sector buffer as the container `ext` names. The two bit-
/// level containers go through POM2's own disk model: the sectors are
/// nibblized exactly as a mounted .dsk is, and written out by the same code
/// that saves one — so what this tool makes is what the emulator would.
/// `volume` goes into the address fields of those two; a sector container
/// has no place for it. The sectors reach the model inside a 2IMG, whose
/// flags word states a volume (TwoImg.h): until 2026-12-23 a bare .dsk did,
/// and every address field said 254 whatever --volume asked.
bool wrap(const std::vector<uint8_t>& dosOrdered, const std::string& ext,
          std::vector<uint8_t>& out, std::string& error, uint8_t volume = 254)
{
    if (ext == ".dsk" || ext == ".do") { out = dosOrdered; return true; }
    if (ext == ".po") { out = pom2::diskbuild::dosOrderToProdosOrder(dosOrdered); return true; }
    if (ext != ".woz" && ext != ".nib") {
        error = "cannot write a " + (ext.empty() ? std::string("file with no extension") : ext) +
                " — name it .dsk, .do, .po, .woz or .nib";
        return false;
    }
    std::error_code ec;
    const fs::path scratch = pom2::tempSiblingPath(fs::temp_directory_path() / "pom2_disk.2mg");
    std::array<uint8_t, 64> header{'2', 'I', 'M', 'G', 'P', 'O', 'M', '2', 64, 0, 1, 0};
    header[16] = volume;                                 // flags: bit 8 = "volume in bits 0-7"
    header[17] = 1;
    header[24] = 64;                                     // data offset, then length
    for (int i = 0; i < 4; ++i)
        header[static_cast<std::size_t>(28 + i)] = static_cast<uint8_t>(dosOrdered.size() >> (8 * i));
    {
        std::ofstream f(scratch, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(header.data()), header.size());
        f.write(reinterpret_cast<const char*>(dosOrdered.data()),
                static_cast<std::streamsize>(dosOrdered.size()));
        if (!f) { error = "cannot write " + pom2::utf8(scratch); return false; }
    }
    auto image = std::make_unique<DiskImage>();          // 242 KB: not on the stack
    const bool loaded = image->loadFile(pom2::utf8(scratch));   // format 0: DOS order
    fs::remove(scratch, ec);
    if (!loaded) { error = image->getLastError(); return false; }

    std::vector<DiskImage::TrackBuffer> surface(DiskImage::kTracks);
    for (int t = 0; t < DiskImage::kTracks; ++t)
        for (int i = 0; i < DiskImage::kNibblesPerTrack; ++i)
            surface[static_cast<std::size_t>(t)][static_cast<std::size_t>(i)] =
                image->nibbleAt(t, i);
    if (ext == ".woz") {
        out = DiskImage::buildWozFromSurface(surface, /*thirteenSector=*/false);
    } else {
        out.clear();
        out.reserve(static_cast<std::size_t>(DiskImage::kTracks) * DiskImage::kNibblesPerTrack);
        // A .nib's track is the whole 6656: the slots a turn has no room for
        // (DiskImage::kSectorTrackNibbles) become sync bytes.
        for (auto& track : surface) {
            for (std::size_t i = track.size(); i > 0 && track[i - 1] == 0; --i) track[i - 1] = 0xFF;
            out.insert(out.end(), track.begin(), track.end());
        }
    }
    return true;
}

bool parseHex(const char* text, long& out)
{
    std::string s = text;
    if (!s.empty() && s[0] == '$') s.erase(0, 1);
    else if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s.erase(0, 2);
    char* end = nullptr;
    out = std::strtol(s.c_str(), &end, 16);
    return !s.empty() && *end == '\0' && out >= 0 && out <= 0xFFFF;
}

int commandNew(const std::vector<std::string>& args, bool force)
{
    enum class Kind { None, Dos33, Prodos, Unformatted } kind = Kind::None;
    std::string path;
    std::optional<std::string> name;
    std::optional<long> volume, blockCount;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        const auto value = [&](long lo, long hi, std::optional<long>& out) {
            char* end = nullptr;
            if (i + 1 >= args.size()) return false;
            const long number = std::strtol(args[++i].c_str(), &end, 10);
            if (*end != '\0' || number < lo || number > hi) return false;
            out = number;
            return true;
        };
        if (a == "--dos33" || a == "--prodos" || a == "--unformatted") {
            const auto requested = a == "--dos33" ? Kind::Dos33 :
                                   a == "--prodos" ? Kind::Prodos : Kind::Unformatted;
            if (kind != Kind::None && kind != requested) {
                std::fprintf(stderr, "new: choose only one of --dos33, --prodos and --unformatted\n");
                return 1;
            }
            kind = requested;
        } else if (a == "--volume") {
            if (!value(1, 254, volume)) { std::fprintf(stderr, "--volume expects 1..254\n"); return 1; }
        } else if (a == "--blocks") {
            if (!value(16, 65535, blockCount)) { std::fprintf(stderr, "--blocks expects 16..65535\n"); return 1; }
        } else if (a == "--name") {
            if (i + 1 >= args.size()) { usage(); return 1; }
            name = args[++i];
        } else if (path.empty() && !a.empty() && a[0] != '-') path = a;
        else { usage(); return 1; }
    }
    if (path.empty() || kind == Kind::None) {
        std::fprintf(stderr, "new: give an image name and one of --dos33, --prodos, --unformatted\n");
        return 1;
    }
    if (volume && kind != Kind::Dos33) {
        std::fprintf(stderr, "new: --volume requires --dos33\n");
        return 1;
    }
    if ((name || blockCount) && kind != Kind::Prodos) {
        std::fprintf(stderr, "new: --name and --blocks require --prodos\n");
        return 1;
    }
    const std::string ext = lowerExtension(path);
    std::vector<uint8_t> out;
    std::string error;

    if (kind == Kind::Prodos) {
        const auto blocks = blockCount.value_or(280);
        std::vector<uint8_t> volumeBytes =
            pom2::prodosfs::ProDOSDisk::format(static_cast<uint32_t>(blocks), name.value_or("NEW.DISK"), error);
        if (volumeBytes.empty()) { std::fprintf(stderr, "%s\n", error.c_str()); return 1; }
        // Block 0 is the boot block; ours says the disk is not a startup
        // disk rather than running zeros (the PROM loads its first half).
        const std::vector<uint8_t> boot = pom2::diskbuild::notBootableSector();
        std::copy(boot.begin(), boot.end(), volumeBytes.begin());
        if (blocks == 280 && ext != ".po" && ext != ".hdv") {
            // A floppy-sized volume in a sector or bit-level container.
            if (!wrap(pom2::diskbuild::prodosOrderToDosOrder(volumeBytes), ext, out, error)) {
                std::fprintf(stderr, "%s\n", error.c_str());
                return 1;
            }
        } else if (ext == ".po" || ext == ".hdv") {
            out = std::move(volumeBytes);
        } else {
            std::fprintf(stderr, "a %ld-block ProDOS volume is not a 5.25\" disk: name it .po "
                                 "or .hdv\n", blocks);
            return 1;
        }
    } else if (kind == Kind::Dos33) {
        const auto number = static_cast<uint8_t>(volume.value_or(254));
        if (!wrap(pom2::diskbuild::blankDos33(number), ext, out, error, number)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
    } else {
        // "Never formatted" has no representation in a WOZ POM2 would mount
        // (a WOZ with no track is refused) and a .nib of zeros is not a disk.
        if (ext != ".dsk" && ext != ".do" && ext != ".po") {
            std::fprintf(stderr, "an unformatted disk is a .dsk, .do or .po of zeros; mount it "
                                 "with POM2's New Blank (or --blank-disk) and INIT it\n");
            return 1;
        }
        out.assign(pom2::diskbuild::kImageBytes, 0);
    }
    if (!writeImage(path, out, force)) return 1;
    std::printf("%s: %zu bytes\n", path.c_str(), out.size());
    return 0;
}

int commandBoot(const std::vector<std::string>& args, bool force)
{
    std::vector<std::string> names;
    long load = 0x0900, entry = -1;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a == "--load" || a == "--entry") {
            long v = 0;
            if (i + 1 >= args.size() || !parseHex(args[++i].c_str(), v)) {
                std::fprintf(stderr, "%s expects a hex address\n", a.c_str());
                return 1;
            }
            (a == "--load" ? load : entry) = v;
        } else if (!a.empty() && a[0] != '-') names.push_back(a);
        else { usage(); return 1; }
    }
    if (names.size() != 2) { usage(); return 1; }
    if (sameHostFile(names[0], names[1])) {
        std::fprintf(stderr, "boot: choose a different output file from the input binary\n");
        return 1;
    }
    std::vector<uint8_t> payload;
    if (!pom2::hosttool::readInput(names[1], payload)) {
        std::fprintf(stderr, "%s: cannot read\n", names[1].c_str());
        return 1;
    }
    pom2::diskbuild::DirectBootSpec spec;
    spec.loadAddress  = static_cast<uint16_t>(load);
    spec.entryAddress = static_cast<uint16_t>(entry < 0 ? load : entry);
    std::vector<uint8_t> sectors, out;
    std::string refusal;
    if (!pom2::diskbuild::directBoot(payload, spec, sectors, refusal)) {
        std::fprintf(stderr, "%s: %s\n", names[1].c_str(), refusal.c_str());
        return 1;
    }
    if (!wrap(sectors, lowerExtension(names[0]), out, refusal)) {
        std::fprintf(stderr, "%s\n", refusal.c_str());
        return 1;
    }
    if (!writeImage(names[0], out, force)) return 1;
    std::printf("%s: boots %zu bytes at $%04X, entry $%04X (%zu sector(s))\n", names[0].c_str(),
                payload.size(), spec.loadAddress, spec.entryAddress,
                pom2::diskbuild::directBootSectors(spec.loadAddress, payload.size()));
    return 0;
}

/// The INFO fields a person wants to see. Read at the reference's fixed
/// position; `inspect` has already said whether the file is a WOZ at all.
void printInfoFields(const std::vector<uint8_t>& f)
{
    constexpr std::size_t kInfo = 20;
    if (f.size() < kInfo + 60 || f[3] != '2') return;
    const uint8_t version = f[kInfo];
    std::string creator(reinterpret_cast<const char*>(f.data() + kInfo + 5), 32);
    while (!creator.empty() && creator.back() == ' ') creator.pop_back();
    std::printf("INFO version %d, created by \"%s\"%s\n", version, creator.c_str(),
                f[kInfo + 2] ? ", write-protected" : "");
    if (version >= 2) {
        const uint16_t hardware = static_cast<uint16_t>(f[kInfo + 40] | (f[kInfo + 41] << 8));
        const uint16_t ramK     = static_cast<uint16_t>(f[kInfo + 42] | (f[kInfo + 43] << 8));
        const std::string list = pom2::woz::hardwareList(hardware);
        std::printf("for: %s", list.empty() ? "not stated" : list.c_str());
        if (ramK) std::printf(", needs %uK", static_cast<unsigned>(ramK));
        std::printf("\n");
    }
}

int commandInfo(const std::vector<std::string>& args)
{
    if (args.size() != 1) { usage(); return 1; }
    std::vector<uint8_t> file;
    if (!pom2::hosttool::readInput(args[0], file)) {
        std::fprintf(stderr, "%s: cannot read\n", args[0].c_str());
        return 1;
    }
    const pom2::woz::Report report = pom2::woz::inspect(file);
    if (!report.isWoz) {
        std::fprintf(stderr, "%s: not a WOZ file\n", args[0].c_str());
        return 1;
    }
    printInfoFields(file);
    std::fputs(pom2::woz::formatReport(report).c_str(), stdout);
    return report.clean() ? 0 : 2;
}

int commandCatalog(const std::string& command, const std::vector<std::string>& args)
{
    const std::size_t count = command == "compare" ? 2 : command == "extract" ? 3 : 1;
    if (args.size() != count) { usage(); return 1; }
    std::string error;
    pom2::DiskCatalog catalog;
    if (!catalog.open(args[0], error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    if (command == "inspect") {
        std::puts(pom2::printableGuestName(catalog.volume()).c_str());
        for (const auto& file : catalog.files())
            // A guest name may hold control bytes: printed as '?' (GuestNameText.h).
            std::printf("%8s  %s%s\n", file.readable ? std::to_string(file.size).c_str() : "?",
                        pom2::printableGuestName(file.path).c_str(),
                        file.directory ? "/" : file.readable ? "" : " (unreadable)");
        return 0;
    }
    if (command == "extract") {
        std::vector<uint8_t> bytes;
        if (catalog.read(args[1], bytes, error)) return writeImage(args[2], bytes, false) ? 0 : 1;
    } else {
        pom2::DiskCatalog after;
        std::vector<pom2::DiskCatalog::Difference> changes;
        if (after.open(args[1], error) && catalog.compare(after, changes, error)) {
            for (const auto& change : changes) {
                using Change = pom2::DiskCatalog::Change;
                const char sign = change.kind == Change::Added ? '+' : change.kind == Change::Removed ? '-' : '~';
                std::printf("%c %s\n", sign, pom2::printableGuestName(change.path).c_str());
            }
            return 0;
        }
    }
    std::fprintf(stderr, "%s\n", error.c_str());
    return 1;
}

int commandImportTrackstar(const std::vector<std::string>& args)
{
    const bool recover = args.size() == 3 && args[2] == "--recover-unanalysed";
    if ((!recover && args.size() != 2) || lowerExtension(args[1]) != ".woz") { usage(); return 1; }
    std::error_code ec;
    const auto path = pom2::fsPath(args[0]);
    const bool regular = fs::is_regular_file(path, ec);
    const auto size = regular ? fs::file_size(path, ec) : 0;
    std::vector<uint8_t> input, output;
    std::string error, note;
    if (!ec && (size == 40 * 6656 || size == 80 * 6656)) {
        input.resize(static_cast<std::size_t>(size));
        std::ifstream in(path, std::ios::binary);
        if (!in.read(reinterpret_cast<char*>(input.data()), input.size()) ||
            in.peek() != std::char_traits<char>::eof() || in.bad()) input.clear();
    }
    if (input.empty()) {
        std::fprintf(stderr, "%s: cannot read a 40- or 80-record Trackstar image\n", args[0].c_str());
        return 1;
    }
    if (!pom2::trackstar::toWoz(input, output, note, error, recover)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    if (!writeImage(args[1], output, false)) return 1;
    std::puts(note.c_str());
    return 0;
}

int commandRecover(const std::vector<std::string>& args, bool force)
{
    if (args.size() != 2) { usage(); return 1; }
    // By FILE, not by spelling: `a.woz` and `./a.woz` (or a hard link, or a
    // symlink) are the same file, and --force would have overwritten it.
    if (sameHostFile(args[0], args[1])) {
        // The damaged file is the evidence; it is never the output.
        std::fprintf(stderr, "recover writes a COPY: give another name for the healthy file\n");
        return 1;
    }
    std::vector<uint8_t> damaged, healthy;
    if (!pom2::hosttool::readInput(args[0], damaged)) {
        std::fprintf(stderr, "%s: cannot read\n", args[0].c_str());
        return 1;
    }
    pom2::woz::Report report;
    std::string error;
    if (!pom2::woz::recover(damaged, healthy, report, error)) {
        std::fprintf(stderr, "%s: %s\n", args[0].c_str(), error.c_str());
        return 1;
    }
    if (!writeImage(args[1], healthy, force)) return 1;
    std::fputs(pom2::woz::formatReport(report).c_str(), stdout);
    std::printf("%s: written\n", args[1].c_str());
    return (report.tracksNotVerifying() == 0 && report.tracksDropped() == 0) ? 0 : 2;
}

}  // namespace

int main(int argc, char** argv)
{
    pom2::Utf8Args utf8Args(argc, argv);   // UTF-8 on Windows too (Utf8Args.h)
    std::vector<std::string> args;
    bool force = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "-h" || a == "--help") { usage(); return 0; }
        if (a == "--force") { force = true; continue; }
        args.push_back(a);
    }
    if (args.empty()) { usage(); return 1; }
    const std::string command = args[0];
    args.erase(args.begin());
    if (command == "new")     return commandNew(args, force);
    if (command == "boot")    return commandBoot(args, force);
    if (command == "info")    return commandInfo(args);
    if (command == "inspect" || command == "compare" || command == "extract")
        return commandCatalog(command, args);
    if (command == "import-trackstar") return commandImportTrackstar(args);
    if (command == "recover") return commandRecover(args, force);
    usage();
    return 1;
}

// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// pom2_cpm — copy files in and out of an Apple II CP/M disk image
// (SoftCard / ALS 16-sector format, see CpmDiskFs.h). No cpmtools needed.
//
//   pom2_cpm disk.dsk ls
//   pom2_cpm disk.dsk get BTERM.ASM [host-file]
//   pom2_cpm disk.dsk put host/BTERM.COM [CPMNAME.EXT]
//   pom2_cpm disk.dsk rm BTERM.COM
//
// **Text is converted** (CpmDiskFs.h): CP/M text is CR LF, ends at a ^Z
// ($1A) and is stored in whole 128-byte records, so a `get` of a source
// file used to hand the host CR LF, a ^Z and the record padding, and a
// `put` of a host file left CP/M bare LF with no end marker. A CP/M file
// carries NO type, so the extension decides (`ASM`, `TXT`, `DOC`, … text;
// `COM`, and `BAS` because BASIC-80 tokenizes, binary) and `--text` /
// `--binary` override it. A file taken off as text is named `.TXT` on the
// host, which is what marks it on the way back.
//
// `--order dos|prodos|cpm` names the image's sector order when its extension
// and its directory disagree, or a disk reads both ways; without it the
// extension is a hint the directory may overrule, and an ambiguous disk is
// warned about.
//
// `-u N` selects user area N (default 0). The image is rewritten through
// the same durable temp + rename commit as every POM2 write-back, keeping
// its permissions; a write-protected image (host read-only bit, the notch
// — MediaNotch.h) is refused. Do not edit an image a running POM2 has
// mounted: the running machine never sees your edit, and what its guest
// writes next is saved to a `.guest-…` copy beside the image.

#include "AtomicFileReplace.h"
#include "CpmDiskFs.h"
#include "GuestNameText.h"
#include "HostFileTag.h"
#include "HostToolFiles.h"
#include "MediaNotch.h"
#include "Utf8Path.h"
#include "Utf8Args.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

void usage()
{
    std::fprintf(stderr,
        "Usage: pom2_cpm [-u USER] [--order dos|prodos|cpm] [--text|--binary]\n"
        "                IMAGE COMMAND [ARGS]\n"
        "\n"
        "IMAGE is a 140 KB Apple II CP/M disk (.dsk/.do DOS order, .po ProDOS order,\n"
        ".cpm CP/M order).\n"
        "\n"
        "  --                         treat all following arguments as literal names\n"
        "\n"
        "  ls                         list all user areas, or only USER with -u\n"
        "  get NAME [HOSTFILE]        extract NAME (default: same name, cwd)\n"
        "  put HOSTFILE [NAME]        add or replace (default: host file name)\n"
        "  rm NAME                    delete\n"
        "\n"
        "  -u USER                    user area 0-15 (default 0)\n"
        "  --unseen                   get, rm: the file `ls` marks UNSEEN BY CP/M, never\n"
        "                             the one CP/M sees under the same name; get then\n"
        "                             needs a HOSTFILE\n"
        "  --order dos|prodos|cpm     the image's sector order, whatever the\n"
        "                             extension says (settles an ambiguous disk)\n"
        "  --text                     convert: CR LF <-> LF, ^Z ends the text\n"
        "  --binary                   no conversion, byte for byte\n"
        "\n"
        "CP/M files carry no type, so the extension decides: ASM MAC LIB PRN\n"
        "SYM HEX SUB DOC TXT ME FOR COB PAS C H BAK are text, everything else\n"
        "(COM, and BAS, which BASIC-80 tokenizes) is binary. A file taken off\n"
        "as text is named .TXT on the host, and that marks it on the way back.\n");
}

} // namespace

int main(int argc, char** argv)
{
    pom2::Utf8Args utf8Args(argc, argv);   // UTF-8 on Windows too (Utf8Args.h)
    int user = 0;
    bool userSpecified = false;
    enum class TextMode { Auto, Text, Binary };
    TextMode textMode = TextMode::Auto;
    bool orderKnown = false;
    bool unseen = false;
    pom2::cpmfs::SectorOrder order = pom2::cpmfs::SectorOrder::Dos;
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--") {
            args.insert(args.end(), argv + i + 1, argv + argc);
            break;
        }
        if (a == "-h" || a == "--help") { usage(); return 0; }
        if (a == "--text")   { textMode = TextMode::Text;   continue; }
        if (a == "--unseen") { unseen = true; continue; }
        if (a == "--binary") { textMode = TextMode::Binary; continue; }
        if (a == "--order") {
            const std::string v = i + 1 < argc ? argv[++i] : "";
            if (v == "dos") order = pom2::cpmfs::SectorOrder::Dos;
            else if (v == "prodos") order = pom2::cpmfs::SectorOrder::Prodos;
            else if (v == "cpm") order = pom2::cpmfs::SectorOrder::Cpm;
            else { std::fprintf(stderr, "--order expects dos, prodos or cpm\n"); return 1; }
            orderKnown = true;
            continue;
        }
        if (a == "-u") {
            if (i + 1 >= argc) { usage(); return 1; }
            char* end = nullptr;
            const long v = std::strtol(argv[++i], &end, 10);
            if (end == argv[i] || *end || v < 0 || v > 15) {
                std::fprintf(stderr, "-u expects 0-15\n");
                return 1;
            }
            user = int(v);
            userSpecified = true;
            continue;
        }
        args.push_back(a);
    }
    if (args.size() < 2) { usage(); return 1; }
    const std::string imagePath = args[0];
    const std::string cmd = args[1];
    if (unseen && !(cmd == "rm" || (cmd == "get" && args.size() == 4))) {
        std::fprintf(stderr, "--unseen goes with rm NAME or get NAME HOSTFILE\n");
        return 1;
    }

    // Two tools at once on one image: this one waits (HostToolFiles.h).
    const pom2::hosttool::ImageTurn turn(imagePath, cmd);
    std::vector<uint8_t> bytes;
    if (!pom2::hosttool::readInput(imagePath, bytes)) {
        std::fprintf(stderr, "%s: cannot read\n", imagePath.c_str());
        return 1;
    }
    pom2::cpmfs::CpmDisk disk;
    std::string error;
    if (!orderKnown) order = pom2::cpmfs::orderForPath(imagePath);
    if (!disk.open(std::move(bytes), order, error, orderKnown)) {
        std::fprintf(stderr, "%s: %s\n", imagePath.c_str(), error.c_str());
        return 1;
    }
    if (disk.orderOverridden())
        std::fprintf(stderr, "%s: the CP/M directory is in %s order, whatever the extension says\n",
                     imagePath.c_str(),
                     disk.order() == pom2::cpmfs::SectorOrder::Prodos ? "ProDOS"
                     : disk.order() == pom2::cpmfs::SectorOrder::Cpm ? "CP/M" : "DOS");
    if (disk.orderAmbiguous())
        std::fprintf(stderr, "%s: warning: %s\n", imagePath.c_str(), disk.ambiguityNote().c_str());
    if (const auto note = disk.strandedNote(); !note.empty())
        std::fprintf(stderr, "%s: warning: %s\n", imagePath.c_str(), pom2::printableGuestName(note).c_str());

    // Checked BEFORE the work, not after — `CHECK_WRITABLE` from the Host
    // File Transfer Card (sbabcoc/ReplicApple2Plus, § 4.1), without its
    // write-a-block-back probe: the notch is the host read-only bit
    // (MediaNotch.h), which costs nothing to read. `commit` asks again.
    auto writable = [&]() -> bool {
        if (!pom2::mediaFileIsReadOnly(imagePath)) return true;
        std::fprintf(stderr, "%s: write-protected\n", imagePath.c_str());
        return false;
    };

    auto commit = [&]() -> int {
        if (!writable()) {
            return 1;
        }
        const std::filesystem::path target(pom2::fsPath(imagePath));
        const std::filesystem::path tmp = pom2::tempSiblingPath(target);
        std::error_code ec;
        if (!pom2::prepareTempPath(tmp, ec)) {
            std::fprintf(stderr, "%s: %s\n", pom2::utf8(tmp).c_str(), ec.message().c_str());
            return 1;
        }
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            f.write(reinterpret_cast<const char*>(disk.image().data()),
                    std::streamsize(disk.image().size()));
            f.close();   // the last bytes go out here, and can fail here
            if (!f) {
                std::filesystem::remove(tmp, ec);
                std::fprintf(stderr, "%s: write failed\n", pom2::utf8(tmp).c_str());
                return 1;
            }
        }
        if (!pom2::replaceMediaFileAtomic(tmp, target, ec)) {
            std::filesystem::remove(tmp, ec);
            std::fprintf(stderr, "%s: %s\n", imagePath.c_str(), ec.message().c_str());
            return 1;
        }
        return 0;
    };

    if (cmd == "ls" && args.size() == 2) {
        for (const auto& f : disk.list()) {
            if (userSpecified && f.user != user) continue;
            std::printf("%2d  %-12s %7u  %3d K%s%s%s%s\n", f.user, pom2::printableGuestName(f.name).c_str(),
                        f.bytes, f.blocks, f.readOnly ? "  R/O" : "",
                        f.system ? "  SYS" : "",
                        f.overwritten ? "  UNSEEN BY CP/M, PARTLY OVERWRITTEN"
                        : f.stranded ? "  UNSEEN BY CP/M" : "",
                        f.firstByte ? (", FROM BYTE " + std::to_string(f.firstByte)).c_str() : "");
        }
        std::printf("%d K free\n", disk.freeBlocks());
        return 0;
    }
    if (cmd == "get" && (args.size() == 3 || args.size() == 4)) {
        std::vector<uint8_t> data;
        const bool asText = textMode == TextMode::Auto
            ? pom2::cpmfs::extensionMeansText(args[2])
            : textMode == TextMode::Text;
        // An explicit HOSTFILE is taken verbatim; otherwise the `.TXT` that
        // marks a converted file on the way back.
        const std::string out = args.size() == 4
            ? args[3] : pom2::cpmfs::hostNameForCpm(args[2], asText);
        // A directory entry holds any byte, and the lookup takes the name as
        // `ls` shows it: `../X.COM` wrote outside the current directory (bug
        // hunt 2026-12-23, the rule pom2_dos33 and pom2_prodos have). An
        // explicit HOSTFILE is the user's path.
        if (args.size() != 4 && pom2::hostNameWouldBePath(out)) {
            std::fprintf(stderr, "%s: the name holds a path separator; "
                                 "give the host file name: get NAME HOSTFILE\n",
                         args[2].c_str());
            return 1;
        }
        if (!disk.readFile(user, args[2], data, error, unseen)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        if (asText) data = pom2::cpmfs::CpmDisk::textFromCpm(data);
        std::error_code sameError;
        if (std::filesystem::equivalent(pom2::fsPath(imagePath), pom2::fsPath(out), sameError)) {
            std::fprintf(stderr, "%s: output points to the source image\n", out.c_str());
            return 1;
        }
        if (!pom2::hosttool::writeOutput(out, data)) { std::fprintf(stderr, "%s: write failed\n", out.c_str()); return 1; }
        if (args.size() == 3 && out != args[2]) std::printf("%s\n", out.c_str());
        return 0;
    }
    if (cmd == "put" && (args.size() == 3 || args.size() == 4)) {
        if (!writable()) return 1;
        std::vector<uint8_t> data;
        if (!pom2::hosttool::readInput(args[2], data)) {
            std::fprintf(stderr, "%s: cannot read\n", args[2].c_str());
            return 1;
        }
        bool nameSaysText = false;
        const std::string derived =
            pom2::cpmfs::cpmNameFromHost(args[2], nameSaysText);
        const bool asText = textMode == TextMode::Auto
            ? nameSaysText || (args.size() == 4 && pom2::cpmfs::extensionMeansText(args[3]))
            : textMode == TextMode::Text;
        if (asText) data = pom2::cpmfs::CpmDisk::textToCpm(data);
        const std::string name = args.size() == 4 ? args[3] : derived;
        if (!disk.writeFile(user, name, data, error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        return commit();
    }
    if (cmd == "rm" && args.size() == 3) {
        if (!writable()) return 1;
        if (!disk.removeFile(user, args[2], error, unseen)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        return commit();
    }
    usage();
    return 1;
}

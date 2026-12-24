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

// HostFileTag — the ONE convention by which a host file name carries an
// Apple II file's type and aux value, so a file can leave a guest volume
// and come back with its type, and a BLOAD needs no `,A` override.
//
//     NAME[#TTAAAA]        TT = ProDOS file type, AAAA = aux / load address
//
// Read as well, never written: `NAME#TTAAAA.ext`, NuLib2's extended form.
// [B] NuLib2 manual (nulib.com/nulib2-manual.htm), `-ee`: the extension goes
//     after the tag, "foo.txt#040000.txt". `hostFileTagLength` has the rule.
//
// CiderPress / SD-CARD-OS metadata tag; POM2's HGR Paint editor saves pages
// as `PIC#062000` (BIN at $2000). The tag is used only when an extension
// cannot carry the same (type, aux) pair back — `hostNameForType` decides.
//
// **This convention outlives every other choice here**: files already
// exported must keep importing faithfully, so it does not change.
//
// It lives in its own file because the POM2 paths that exchange files with
// the host must all spell a type the same way — the ProDOS host folder
// (`ProDOSVolume.cpp`, which owned this code privately until 2026-11-01, and
// `ProDOSHostNameMap.cpp`), `pom2_dos33`, `pom2_prodos`, `HostFileImport`,
// `--load` (`ProgramLoad.cpp`), the fetched-pages file and Disk Contents; the
// Paint and Text editors read it through `hostFileTagLength` and compose it
// themselves (`HgrPaintEditor.cpp` `sdCardTag`, `textpaint/TextPageFiles.h`
// `pageTag`). `pom2_cpm` uses none of it: a CP/M file carries no type
// (`CpmDiskFs.h`). The hazard is the one `SettingRebuild.h`
// records: policy that lives at one call site drifts at the others. The
// lesson the ProDOS decode learned the hard way is pinned in
// `hostNameForType`'s comment — composing an extension regardless made every
// untyped type `.bin` and every aux 0, and a host `PIC#062000` came back as
// a SECOND file `PIC.bin` on every flush.

#ifndef POM2_HOST_FILE_TAG_H
#define POM2_HOST_FILE_TAG_H

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>

namespace pom2 {

// ---------------------------------------------------------------- the tag

/// `#TTAAAA` for (type, aux) — always 7 characters.
std::string hostFileTag(std::uint8_t type, std::uint16_t aux);

/// "TTNAM " for each file type NuLib2 has a name for (`$xx`, `NON` and the two
/// names that end in a blank left out).
/// [B] nulib2/Filename.c gFileTypeNames @ 27bcfcc8.
inline constexpr char kNuLib2TypeNames[] =
    "01BAD 02PCD 03PTX 04TXT 05PDA 06BIN 07FNT 08FOT 09BA3 0ADA3 0BWPF 0CSOS 0FDIR "
    "10RPD 11RPI 12AFD 13AFM 14AFR 15SCL 16PFS 19ADB 1AAWP 1BASP 20TDM 2A8SC 2B8OB "
    "2C8IC 2D8LD 2EP8C 40DIC 41OCR 42FTD 50GWP 51GSS 52GDB 53DRW 54GDP 55HMD 56EDU "
    "57STN 58HLP 59COM 5ACFG 5BANM 5CMUM 5DENT 5EDVU 5FFIN 6BBIO 6DTDR 6EPRE 6FHDV "
    "ABGSB ACTDF ADBDF B0SRC B1OBJ B2LIB B3S16 B4RTL B5EXE B6PIF B7TIF B8NDA B9CDA "
    "BATOL BBDVR BCLDF BDFST BFDOC C0PNT C1PIC C2ANI C3PAL C5OOG C6SCR C7CDV C8FON "
    "C9FND CAICN D5MUS D6INS D7MDI D8SND DBDBM DDDDD E0LBR E2ATK EER16 EFPAS F0CMD "
    "FAINT FBIVR FCBAS FDVAR FEREL FFSYS ";

/// Length of the tag `name` ends in, 0 when it carries none: `#TTAAAA`, or
/// `#TTAAAA.ext` as `nulib2 -ee` writes it.
/// [B] nulib2/Filename.c AddPreservationString @ 27bcfcc8: `.ext` repeats the
///     extension the name already had, at most 4 characters, or else is the
///     type's name; a TXT always takes `.TXT`.
/// Any other `.ext` is no tag, so `NOTES#123456.txt` keeps its name and its
/// type. That is stricter than the two readers: NuLib2's own and [D]
/// CiderPress II AppCommon/AddFileSet.cs:142 @ 9fd58903 take any extension.
/// Inline: the Paint and Text editors build without HostFileTag.cpp.
inline std::size_t hostFileTagLength(const std::string& name)
{
    const std::size_t hash = name.rfind('#');
    if (hash == std::string::npos || name.size() - hash < 7) return 0;
    std::string tail = name.substr(hash);          // "#TTAAAA[.EXT]", upper case
    for (char& c : tail) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    for (std::size_t i = 1; i < 7; ++i)
        if (!std::isxdigit(static_cast<unsigned char>(tail[i]))) return 0;
    if (tail.size() == 7) return 7;
    if (tail[7] != '.' || tail.size() < 9 || tail.size() > 12) return 0;
    const std::string ext = tail.substr(7);
    if (hash >= ext.size()) {                      // the name's own, repeated
        std::string own = name.substr(hash - ext.size(), ext.size());
        for (char& c : own) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (own == ext) return tail.size();
    }
    if (ext.size() != 4) return 0;
    const std::string named = tail.substr(1, 2) + ext.substr(1) + " ";
    return std::string(kNuLib2TypeNames).find(named) != std::string::npos ? tail.size() : 0;
}

/// Strips the tag (`hostFileTagLength`) off `name`, filling `type` / `aux`. False and both
/// untouched when the name carries none.
bool stripHostFileTag(std::string& name, std::uint8_t& type, std::uint16_t& aux);

// ------------------------------------------------- the leading-dot escape
//
// A guest name may start with a period; a host name POM2 writes may not.
//
// [B] ProDOS 8 Technical Reference Manual § 2.1: a filename "may contain
//     capital letters (A-Z), digits (0-9), and periods (.), and it must
//     begin with a letter". That is the MLI's rule, not the directory's: the
//     entry is 15 free bytes, and a system that does not go through the
//     stock MLI check can put a period first.
// [C] A2osX 0.95 does: its release image (A2osX-0.95-STABLE.800.po) carries
//     /ROOT/.PROFILE — the one entry of its 238 that does not begin with a
//     letter — and reads it by that name, so "rename it inside the guest"
//     is not an answer.
// The host side must still never receive a dotfile from a guest (`.git`,
// `.bashrc`, and a folder scan that then hides them). So the period is
// ESCAPED on the way out and restored on the way in, with the escape of the
// convention the tag comes from:
// [B] CiderPress II manual, § NAPS (fadden/CiderPress2 docs/Manual-cp2.md
//     @ 49b67b40): "The escape sequence is '%' followed by the two-digit
//     hexadecimal representation of the character", un-escaped "when the
//     file is added with NAPS enabled" — for a name that carries its tag.
//
//     .PROFILE (TXT)  ⇄  %2ePROFILE#040000
//
// Three deliberate limits. It is the ONE escape POM2 writes and the one it
// reads: a `%` anywhere else in a host name means what it always meant. A
// FILE is un-escaped only when tagged, as NAPS says, so a host file somebody
// calls `%2eNOTES.txt` keeps the name it always got — which is why an
// escaped file always leaves with its tag, never an extension. A DIRECTORY
// cannot carry a tag (NAPS does not escape directory names at all), so
// there the prefix alone decides; that part is POM2's own.
// Until 2026-11-06 the ProDOS host folder counted such an entry as lost data
// and every save of the folder failed.

/// `.NAME` → `%2eNAME`. `name` must start with a period.
std::string hostEscapeLeadingDot(const std::string& name);

/// The host file name for a guest file, the escape included: a name that
/// starts with a period leaves as `%2eNAME#TTAAAA` (always tagged, so the
/// escape counts on the way back in), any other as `hostNameForType`.
std::string hostNameForGuestFile(const std::string& name, std::uint8_t type,
                                 std::uint16_t aux);

/// Takes a leading `%2e` / `%2E` off `hostName`. False, and the name left
/// alone, when it has none or when nothing would remain.
bool stripHostLeadingDotEscape(std::string& hostName);

/// True when a host name built from a guest name would not stay a plain
/// file name in the current directory: it holds '/' or a backslash (the POSIX and
/// Windows separators) or ':' (a Windows drive, `C:X`, or an NTFS stream,
/// `FOO:BAR`). A guest name may hold any of them (DOS 3.3 names and the
/// ProDOS lookup accept printable ASCII, a CP/M directory entry any byte), so
/// the host tools refuse such a DEFAULT name and ask for an explicit one (bug
/// hunts 2026-11-17, 2026-12-09 and 2026-12-23).
bool hostNameWouldBePath(const std::string& hostName);

// ------------------------------------------------- extensions and types

/// ProDOS file type an extension names: `.bas` $FC, `.bin` $06, `.sys` $FF,
/// `.txt` $04, `.int` $FA. An extensionless name is typeless ($00) so the
/// decode adds NO extension and the name round-trips verbatim; any other
/// extension stays in the Apple name, so its type is informational → BIN.
std::uint8_t prodosTypeFromExtension(const std::string& ext);

/// Inverse, for the types an extension can name. `""` for typeless ($00),
/// nullptr when no extension names the type (so the tag must carry it).
const char* extensionForProdosType(std::uint8_t type);

/// Length of the well-known extension `name` ends in, 0 when none. These are
/// stripped off a host name so they don't eat into the Apple name's budget.
std::size_t strippedExtensionLength(const std::string& name);

/// The host file name for an Apple file called `name` of (type, aux):
/// its extension when the parse above would derive exactly this pair back
/// from it, else the `#TTAAAA` tag. Lossless in both directions.
std::string hostNameForType(const std::string& name, std::uint8_t type,
                            std::uint16_t aux);

// --------------------------------------------------------- DOS 3.3 types

/// ProDOS file type for a DOS 3.3 catalog type (lock bit already stripped).
std::uint8_t prodosTypeFromDos33(std::uint8_t dosType);

/// Inverse. False when no DOS 3.3 type maps to `prodosType`.
bool dos33TypeFromProdos(std::uint8_t prodosType, std::uint8_t& dosType);

} // namespace pom2

#endif // POM2_HOST_FILE_TAG_H

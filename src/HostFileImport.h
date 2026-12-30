// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// HostFileImport — what a host file BECOMES when it is put on an Apple
// volume: its Apple name, its type, its aux value and its bytes.
//
// One function, because three things have to be decided in one order and the
// two tools that put files on disks (pom2_dos33, pom2_prodos) must decide
// them the same way — the hazard HostFileTag.h records, one level up:
//
//   1. an AppleSingle wrapper says the type and aux itself (cc65's linker,
//      CiderPress and Cadius write one), and its data fork is the file (one
//      with a resource fork is refused unless the caller drops it). It
//      wins over an EXTENSION: the wrapper travels WITH the bytes, a name
//      is whatever the file was last saved as. It does not win over a
//      `#TTAAAA` tag, and the caller can turn it off (`--no-unwrap`): a guest
//      file whose own bytes are an AppleSingle (a cc65 build kept on a disk)
//      leaves as `NAME#TTAAAA` and must come back as those bytes, not as
//      what they wrap.
//   2. otherwise the host name says it, by the convention HostFileTag.h owns
//      (`NAME#TTAAAA`, else the extension). An untagged Applesoft file gets
//      aux $0801, the load address BASIC.SYSTEM writes and the one `.bas`
//      carries out (HostFileTag.cpp `hostNameForType`), so a BAS file taken
//      off as `HELLO.bas` comes back at $0801, not $0000.
//      A type (and aux) the caller imposes (`-t`, `-a`) replaces what the
//      name or the wrapper said BEFORE step 3, so the effective type decides.
//   3. an Applesoft file that is a TEXT LISTING is tokenized. `HELLO.bas`
//      can be either the program as the disk stores it (what `get` writes)
//      or the listing someone typed in an editor; only the second is text,
//      and a stored program always holds $00 line terminators, so the two
//      cannot be confused. Without this a listing went onto the disk as a
//      file of type A whose bytes were ASCII — it catalogued, and RUN gave
//      ?SYNTAX ERROR or worse. Only the EFFECTIVE type counts: `-t T` on a
//      `.bas` listing stores text, `-t A` on a `.txt` listing tokenizes it.
//
// Text files (line endings, DOS 3.3's high bit) are NOT converted here: each
// file system has its own form, and its tool owns it.

#ifndef POM2_HOST_FILE_IMPORT_H
#define POM2_HOST_FILE_IMPORT_H

#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

inline constexpr std::uint8_t  kProdosTypeApplesoft = 0xFC;
inline constexpr std::uint16_t kApplesoftLoadAddress = 0x0801;

/// The address an Applesoft program was saved from, read in its line links: a
/// DOS 3.3 A file does not state it. BASIC.SYSTEM moves the links by load address
/// minus aux ([C] run under ProDOS 2.4.3), so a program saved at $4001 needs aux
/// $4001. Links that do not agree on one address: $0801.
inline std::uint16_t applesoftLoadAddress(const std::vector<std::uint8_t>& program)
{
    std::size_t at = 0;
    long base = -1;
    while (at + 1 < program.size() && program[at + 1] != 0) {
        const long link = program[at] | program[at + 1] << 8;
        std::size_t next = at + 4;
        while (next < program.size() && program[next] != 0) ++next;
        if (next >= program.size()) return kApplesoftLoadAddress;      // cut in a line
        at = next + 1;
        const long from = link - static_cast<long>(at);
        if (from < 0x0800 || (base >= 0 && from != base)) return kApplesoftLoadAddress;
        base = from;
    }
    if (base < 0 || at + 1 >= program.size()) return kApplesoftLoadAddress;   // empty, or no end mark
    return static_cast<std::uint16_t>(base);
}

struct ImportedFile {
    std::vector<std::uint8_t> data;
    std::string   name;             ///< the Apple name the host name implies (tag / known extension off)
    std::uint8_t  type = 0;         ///< ProDOS file type
    std::uint16_t aux  = 0;         ///< ProDOS aux type (a BIN's load address)
    bool          auxStated = false;///< false: nothing said the aux, the caller's default applies
    std::string   note;             ///< what was done to the bytes, for the tool to print; may be empty
};

/// True when `data` reads as a typed listing rather than a stored program:
/// first nonblank character is a digit, with no embedded NUL terminators.
bool looksLikeBasicListing(const std::vector<std::uint8_t>& data);

/// Convert LF and CRLF to the CR line endings used by ProDOS text files.
std::vector<std::uint8_t> textToProdos(const std::vector<std::uint8_t>& host);

struct ImportOptions {
    bool tokenizeListings  = true;  ///< false keeps an Applesoft text listing as the bytes it is
    bool dropResourceFork  = false; ///< store an AppleSingle's data fork alone
    bool unwrapAppleSingle = true;  ///< false: AppleSingle bytes are the file itself
    int  type = -1;                 ///< a ProDOS type the caller imposes (-t); -1: none
    int  aux  = -1;                 ///< an aux the caller imposes (-a); -1: none
};

/// `hostPath`: only its file name is used. False (with `error`) when an
/// AppleSingle wrapper is malformed, carries a resource fork and
/// `dropResourceFork` is false, or a listing does not tokenize — the message
/// names the line.
bool importHostFile(const std::string& hostPath, const std::vector<std::uint8_t>& bytes,
                    ImportedFile& out, std::string& error, const ImportOptions& options);

/// The same with no type, aux or unwrap imposed.
inline bool importHostFile(const std::string& hostPath, const std::vector<std::uint8_t>& bytes,
                           ImportedFile& out, std::string& error, bool tokenizeListings = true,
                           bool dropResourceFork = false)
{
    ImportOptions options;
    options.tokenizeListings = tokenizeListings;
    options.dropResourceFork = dropResourceFork;
    return importHostFile(hostPath, bytes, out, error, options);
}

}  // namespace pom2

#endif  // POM2_HOST_FILE_IMPORT_H

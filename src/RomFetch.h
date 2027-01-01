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

// RomFetch — pull the Apple II dumps POM2 actually probes: first from POM2's
// own archive on archive.org (kPom2RomArchiveUrl, one zip), then, for any
// entry it cannot supply, from RetroBIOS
// (https://github.com/Abdess/retrobios, bios/Apple/Apple II plus MAME's
// card romsets under bios/Arcade).
//
// Since RetroBIOS PR #75 (merged 2026-09-14) the collection covers every
// dump POM2 probes and can legally point a user at: the //c / //c+
// firmware, the Liron and Workstation Card images, the ThunderClock+,
// CFFA 65C02 and TransWarp EPROMs, and the European character
// generators. It dropped 26 of them on 2026-10-20/22 ("copies only an
// install provides" — POM2 0.9.9 did bundle them) and took them back with
// PR #86 (merged 2026-11-05) once POM2 1.1.0 shipped no firmware at all;
// that PR also added the DAN ][ EPROM, so from then until 2026-12-17 RetroBIOS
// served the whole catalogue, on its `main` as at the pin. It does again since
// its PR #90 (merged 2026-12-30), which brought the SSI-263A and UniDisk 3.5
// dumps added that day.
// What it still cannot
// serve is alternate SPELLINGS of names
// that are served (`342-0135-b.64.rom` and `342-0133-a.chr.rom` behind
// the //e Unenhanced pair, ClockCard's markadev filename, the
// TransWarp's) and the FR-Canadian UNENHANCED character ROM, which has no
// upstream copy under its own name: RetroBIOS's apple2e_char_fr.rom is the
// same bytes and is fetched in its place. Every destRel maps onto a name in
// SystemProfile / RomCatalog / CharRomCatalog, so a missing file here is
// a missing file the ROM Status panel already knows about. A file that is
// present AND is the expected dump is left alone. One that is present but
// is not — a damaged dump, or a variant POM2 has no digest for; it cannot
// tell them apart — is replaced, after the old file is copied to
// userDataDir()/roms-replaced/. If that copy fails, nothing is replaced.
//
// Host-side only. HTTPS goes through the system `curl` so POM2 does not
// grow a TLS dependency; the MAME zips left are read in-process
// (`ZipMember.h`, stored and deflate — no host `unzip` / `tar`). The browser build has no helper processes: the fetch
// returns a clear error and the panel greys the button.

#ifndef POM2_ROM_FETCH_H
#define POM2_ROM_FETCH_H

#include "Sha256.h"   // sha256Hex, which the fetch test and the import share

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace pom2 {

/// One RetroBIOS object that becomes one file under roms/.
struct RomFetchEntry {
    const char* destRel;       ///< As probed everywhere else: "roms/apple2e.rom"
    const char* label;         ///< Shown in the panel while this item runs.
    std::size_t expectedSize;  ///< Reject the download on a mismatch. 0 = any.
    const char* url;           ///< raw.githubusercontent.com file or zip, or kPom2RomArchiveUrl (archive-only); null = import-only.
    /// Single zip member to extract. Null when `url` is already the dump —
    /// which, since RetroBIOS PR #75 published loose copies, is most
    /// entries. The others live only inside MAME romsets: the mouse slot
    /// eprom, the Super Serial Card EPROM, the 1981 Grappler EPROM, the
    /// Apple Parallel Interface PROM, the unenhanced //e firmware, the four
    /// Videx Videoterm dumps (a2mouse.zip, a2ssc.zip, a2grappler.zip,
    /// a2pic.zip, apple2e.zip, a2vidtrm.zip), and the later cards — Slinky,
    /// Applicard, UltraTerm, CCS 7710, the Votrax SC-01A and the SCSI Rev C
    /// (a2memexp, a2aplcrd, a2ulttrm, a2ultrme, ccs7710, votrax, a2scsi). `rom_fetch` names every one of them.
    const char* zipMember;
    /// Null-terminated extra members concatenated AFTER `zipMember`, in
    /// order. The unenhanced //e is the case: MAME keeps that firmware as
    /// two 8 KB chips and POM2 probes the single 16 KB image, which is
    /// 342-0135-B ($C000-$DFFF) followed by 342-0134-A ($E000-$FFFF).
    const char* const* zipConcat;
    /// CRC32 (IEEE) of the dump POM2 vouches for, or 0 when there is no
    /// reference. A download that matches `expectedSize` and not this is a
    /// DIFFERENT file — a mirror serving another revision, or an error page
    /// padded to length — and installing it over the user's roms/ turns into
    /// "it doesn't boot" days later. Mirrors `RomCatalogEntry::knownCrc`,
    /// which cannot be included here: RomCatalog.h is a frontend header and
    /// this is a runtime one (cmake/Pom2Architecture.cmake).
    std::uint32_t expectedCrc;
    const char*   crcLabel;
    /// Lowercase hex SHA-256 of the dump, or nullptr when POM2 has no
    /// reference for it. CRC32 is an ERROR detector: a 32-bit non-
    /// cryptographic checksum anyone can collide on purpose, so a mirror (or
    /// anything between it and here) could serve a chosen file that matches
    /// both the size and the CRC. SHA-256 is what makes the gate mean
    /// "this is the dump POM2 vouches for" rather than "this is not
    /// corrupted". Computed from the dumps RetroBIOS serves (the repository
    /// and the packages hold no ROM). Verified before install.
    const char*   expectedSha256;
    /// A LOCAL file of this size also counts as "already present", even
    /// though a fresh download must still match `expectedSize`. 0 = none.
    /// The II+ firmware is the case that needs it, now the other way round:
    /// RetroBIOS publishes the 20 KB dump (4 KB pad + the
    /// $C000-$FFFF firmware), so that is what a fresh fetch must match — but
    /// a tree holding the 12 KB six-chip image POM2 used to assemble out of
    /// apple2p.zip has a legitimate II+ firmware too and must not be
    /// overwritten. Without this field the "present is not the same as
    /// CORRECT" re-check in romsToFetch() calls a working ROM missing on
    /// every launch, and "Download missing ROMs" replaces it (bug hunt #10).
    std::size_t   altPresentSize;
};

/// Human-facing home of the collection. The panel quotes this; tests pin it.
constexpr const char* kRetroBiosSourceUrl =
    "https://github.com/Abdess/retrobios/tree/main/bios";

/// Every catalog URL is read at ONE pinned RetroBIOS commit, never `main`.
/// On 2026-10-20/22 RetroBIOS dropped the loose copies POM2's PR #75 had
/// added ("drop copies only an install provides") and moved several card
/// romsets, and 26 of the 45 URLs answered 404 — so the Download button of
/// the v1.0.0 release fetched 19 dumps out of 45. A commit is immutable:
/// what it served the day the catalog was checked, it serves for good. The
/// SHA-256 gate below still checks every byte. Moving the pin is a
/// deliberate act: point it at a commit where every URL resolves, then run
/// the `rom_fetch_live` probe (it downloads the whole catalog).
///
/// The pin, and why it moved:
///   f71b0061  2026-09 → 2026-11-06. The last commit before the removal;
///             from 2026-10-20 it was the only place 22 of the dumps existed.
///   441d4129  2026-11-06 → 2027-01-01. The merge of PR #86, which restored them:
///             a commit of RetroBIOS's `main` line, so the catalogue no
///             longer hangs on history `main` had left behind. Two card
///             romsets had moved meanwhile (a2mouse.zip and a2ssc.zip, from
///             bios/Arcade/MAME to bios/Arcade/Arcade) and their URLs
///             followed; the CCS 7710 PROMs and the DAN ][ EPROM gained a
///             RetroBIOS source (romArchiveOnly).
///   af046aa5  since 2027-01-01. The merge of PR #90: apple2p.rom with its
///             IRQ vector corrected (RELEASE-012), ssi263a.bin and
///             unidisk.bin. The 16-sector Disk II PROM is disk2-16boot.rom
///             there: RetroBIOS dropped the identical DiskII/boot-16.rom.
#define POM2_RETROBIOS_COMMIT "af046aa564ce9e4b34fb433605958f0639abd205"
#define POM2_RETROBIOS_RAW \
    "https://raw.githubusercontent.com/Abdess/retrobios/" POM2_RETROBIOS_COMMIT "/"

constexpr const char* kRetroBiosCommit    = POM2_RETROBIOS_COMMIT;
constexpr const char* kRetroBiosRawPrefix = POM2_RETROBIOS_RAW;

/// The PRIMARY source since 2026-10-29: POM2's own archive on archive.org,
/// one zip holding every catalogued dump as `roms/<the name POM2 probes>`
/// (`romArchiveMember`). Item `pom2_firm_202612` since 2026-12-17 (four dumps
/// added: SC-01A, SSI-263A, UniDisk 3.5, SCSI Rev C); `pom2_firm_202611`
/// from 2026-11-19 (the corrected ][+ dump, RELEASE-012); `pom2_firm` from 2026-11-01, after the
/// first item (`pom2_roms_202610`) went dark on 2026-10-31. Fetched once per run; each member passes the same
/// size / CRC32 / SHA-256 gate as a RetroBIOS download, so the archive does
/// not have to be trusted — only to be right. Any entry it cannot supply
/// (archive unreachable, member absent or not the expected dump) is fetched
/// from RetroBIOS at the pinned commit, the SECONDARY source.
constexpr const char* kPom2RomArchiveUrl =
    "https://archive.org/download/pom2_firm_202612/pom2_firm.zip";

const std::vector<RomFetchEntry>& romFetchCatalog();

/// False for an IMPORT-ONLY entry (`url` null): a dump a card probes that no
/// source serves. RomImport still identifies it; romsToFetch() skips it.
/// None is since 2026-12-17: the three that were (SSI-263A, UniDisk 3.5, SCSI
/// card) are in the archive. The predicate stays for the next one.
bool romDownloadable(const RomFetchEntry& e);

/// True when `destRel` is catalogued for import but NO source can download
/// it (every entry naming it is import-only). The ROM Status panel says
/// "import only" there instead of counting it with the dumps "Download
/// missing ROMs" would fetch. False for a path the fetch catalogue does not
/// list at all — nothing identifies an import of that one either.
bool romImportOnly(const char* destRel);

/// True when `e.url` IS the POM2 archive: a dump RetroBIOS has no copy of.
/// Served from the archive's member like every other entry, but with no
/// fallback — when the archive is down its error is the archive's, and
/// RetroBIOS is not asked. Two are since 2026-12-17: the SSI-263A parameter
/// ROM and the UniDisk 3.5 ROM.
bool romArchiveOnly(const RomFetchEntry& e);

/// The member of the POM2 archive that holds `e`: "roms/" + its file name.
std::string romArchiveMember(const RomFetchEntry& e);

/// The exact argv (after argv[0]) POM2 hands `curl` for one download.
/// Exposed so the test can pin the hardening flags: a `-fsSL` that silently
/// followed an HTTPS→HTTP redirect, or a download with no size ceiling, is
/// not something a comment can keep true.
std::vector<std::string> curlDownloadArgs(const std::string& url,
                                          const std::string& outPath);

/// Largest total DECOMPRESSED size POM2 will unpack out of a fetched zip.
constexpr std::size_t kMaxUnpackedZipBytes = 64u * 1024u * 1024u;

/// Sum the uncompressed sizes in a zip's central directory. Returns false
/// (with `err` set) when the archive is malformed or would expand past
/// `kMaxUnpackedZipBytes` — the zip-bomb gate, applied BEFORE anything is
/// unpacked.
bool zipUnpackedSizeWithinCap(const std::vector<std::uint8_t>& zip,
                              std::uintmax_t& totalOut,
                              std::string& err);

/// Where a download or an import goes: POM2's own `roms/` — the first one
/// in the search roots outside the per-user data dir, i.e. the `roms/`
/// beside the binary in a portable package (which ships no firmware since
/// 2026-10-29), ./roms in a source checkout, when `romsDirTakesDownloads`
/// accepts it; else `userDataDir()/roms`, which is searched first and so is
/// still what the machine loads (AppImage, .deb, macOS .app). Never creates
/// anything — `fetchMissingRoms` does, when it runs.
std::filesystem::path writableRomsDir();

/// True when POM2 may add dumps to `romsDir`: a writable directory that is
/// not inside a macOS `.app` (a file added to a notarized bundle breaks its
/// seal, and an app update replaces the whole bundle), nor in a folder Scoop
/// installed (an uninstall deletes it, an update moves to another).
bool romsDirTakesDownloads(const std::filesystem::path& romsDir);
/// Where an install of `destRel` goes: `destRoot`, or an earlier search
/// root that takes downloads, whose wrong dump would otherwise shadow it (RomFetch.cpp).
std::filesystem::path romInstallTarget(const char* destRel, const std::filesystem::path& destRoot);

/// Where a dump that an install replaces is kept.
std::filesystem::path replacedRomsDir();

/// `p` with the home directory written `~`, for the messages that name a
/// folder (the panel summary, the first-launch offer).
std::string displayPath(const std::filesystem::path& p);

/// Entries whose destRel does not resolve through findResource() — the
/// same "missing" the ROM Status panel reports. `present` overrides the
/// probe for tests.
std::vector<const RomFetchEntry*> romsToFetch(
    const std::function<bool(const char* destRel)>& present);

std::vector<const RomFetchEntry*> romsToFetch();

/// Install downloaded bytes at `dest` the way a fetch does: the entry's
/// size / CRC32 / SHA-256 gates first, then — if `dest` already exists — a
/// copy of the old file into userDataDir()/roms-replaced/ (its path comes
/// back in `backupOut`), then the atomic replace. Any failure refuses and
/// leaves `dest` untouched; a failed backup means no replacement at all.
bool installFetchedRom(const std::filesystem::path& dest,
                       const RomFetchEntry& entry,
                       const std::vector<std::uint8_t>& bytes,
                       std::string& err, std::string& backupOut);

/// The planner's verdict on a dump already on disk: true when `have` is the
/// dump the entry describes, or the entry's legitimate alternate
/// (`altPresentSize`). Exposed so the test can check the rule on synthetic
/// bytes without depending on which search root findResource hits first.
bool localDumpAcceptable(const RomFetchEntry& e, const std::vector<std::uint8_t>& have);

struct RomFetchResult {
    int         saved   = 0;
    int         skipped = 0;
    int         failed  = 0;
    /// Of `saved`: how many replaced a present file that was not the
    /// expected dump. The old one is kept under userDataDir()/roms-replaced.
    int         replaced = 0;
    int         fromArchive   = 0;  ///< Of `saved`: from the POM2 archive.
    int         fromRetroBios = 0;  ///< Of `saved`: from RetroBIOS (the fallback).
    std::string error;     ///< Set when the run could not start (no curl, …).
    std::string summary;   ///< One line for the panel, always filled on return.
};

using RomFetchProgress = std::function<void(int done, int total,
                                            const char* label)>;

/// Polled between (and inside) downloads. Return true to abandon the run.
/// Exists because the fetch is a background thread the panel's destructor
/// JOINS: without a way to say stop, quitting mid-download blocked the whole
/// application behind curl's 90-second `--max-time`.
using RomFetchCancel = std::function<bool()>;

/// Download every entry `romsToFetch()` lists into `destRoot` (typically
/// writableRomsDir()): missing ones, and present ones that are not the
/// expected dump. A present file is never destroyed — it is copied to
/// userDataDir()/roms-replaced/ first, and left alone if that fails.
/// Safe to call from a worker thread — no ImGui, no emulator lock.
/// Which sources a run may use. Both by default; the live probe checks
/// each one alone.
struct RomFetchSources {
    bool archive   = true;
    bool retroBios = true;
    /// Replaces curl: write `url`'s body to `dest`, or return false with
    /// `err` set. Empty = curl. For tests, which play the servers (a dark
    /// archive answering 403, or 200 with an HTML page).
    std::function<bool(const std::string& url, const std::filesystem::path& dest,
                       std::string& err)> download;
};

RomFetchResult fetchMissingRoms(const std::filesystem::path& destRoot,
                                const RomFetchProgress& progress = {},
                                const RomFetchCancel& cancelled = {},
                                RomFetchSources sources = {});

}  // namespace pom2

#endif  // POM2_ROM_FETCH_H

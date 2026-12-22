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

// CpmDiskFs — the CP/M 2.2 file system of an Apple II 5.25" image, so a
// host can list, extract, add and delete files without cpmtools.
//
// Geometry: the Microsoft SoftCard format, which the ALS CP/M Card's 16-
// sector disks share (cpmtools `apple-do`):
//
//   35 tracks × 16 sectors × 256 bytes, 3 reserved (system) tracks,
//   1 KB blocks, 64 directory entries in blocks 0-1, 8-bit block numbers
//   (16 per extent, EXM = 0, 128 records per extent).
//
// CP/M's logical 256-byte sector n of a track is DOS 3.3 LOGICAL sector
// kSkew[n] — its index in a DOS-order image (cpmtools `skewtab
// 0,6,12,3,9,15,14,5,11,2,8,7,13,4,10,1`; read back off cpm22.dsk, whose
// directory sits in DOS sectors 0/6/12 of track 3). [B] Beneath Apple DOS
// Fig. 3.24, p. 3-23 (page image), composed with its DOS 3.3 column, gives
// the same table. A ProDOS-order image (.po) stores the same sectors in
// another order; `kDosToProdos` maps one to the other. A `.cpm` image (the
// Apple II Documentation Project's ALS 3.01C disks) is in CP/M's own order:
// logical sector n of a track at position n, i.e. already de-skewed.
//
// The data area is 32 tracks = 128 blocks. The 56K/60K sysgens go further:
// cpm60k.dsk carries a user-31 "cp/m.sys" entry on blocks 128-139, whose
// track number wraps past 34 onto tracks 0-2 — the system tracks seen
// through the file system. Reads follow that wrap; writes never allocate
// past block 127, and every block any entry names (user 0-31) is in use.
//
// CP/M 3's directory label (user $20), SFCB date stamps (user $21) and XFCB
// passwords (user $10 + the file's) are accepted and left as they are: they name no blocks.

#ifndef POM2_CPM_DISK_FS_H
#define POM2_CPM_DISK_FS_H

#include <cstdint>
#include <string>
#include <vector>

namespace pom2::cpmfs {

enum class SectorOrder { Dos, Prodos, Cpm };

inline constexpr std::size_t kImageBytes   = 35u * 16u * 256u;   // 143 360
inline constexpr int         kReservedTracks = 3;
inline constexpr int         kBlockBytes   = 1024;
inline constexpr int         kDirEntries   = 64;
inline constexpr int         kDataBlocks   = 128;   // allocatable: 0..127
inline constexpr int         kMaxReadBlock = 139;   // 60K system wrap

/// DOS 3.3 logical sector (index in a DOS-order track) holding CP/M logical
/// sector n of a track.
inline constexpr uint8_t kSkew[16] = {
    0, 6, 12, 3, 9, 15, 14, 5, 11, 2, 8, 7, 13, 4, 10, 1 };
/// Position in a ProDOS-order track of DOS 3.3 logical sector d.
inline constexpr uint8_t kDosToProdos[16] = {
    0, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 15 };

/// Position in a CP/M-order track of DOS 3.3 logical sector d (kSkew inverted).
inline constexpr uint8_t kDosToCpm[16] = {
    0, 15, 9, 3, 13, 7, 1, 11, 10, 4, 14, 8, 2, 12, 6, 5 };

/// `.po` → ProDOS order, `.cpm` → CP/M order; anything else (.dsk, .do) → DOS.
SectorOrder orderForPath(const std::string& path);

// ---- What is text, and what the host file is called
//
// A CP/M file carries NO type — not a tag, not an aux value, nothing (so
// `HostFileTag.h`'s `#TTAAAA` never appears on a CP/M file). The extension
// is all there is, so it supplies the default and the user overrides it.

/// Whether `name`'s extension means text by default: ASM, MAC, LIB (sources
/// and macro libraries), PRN, SYM (listings, symbol tables), HEX (Intel
/// HEX), SUB (SUBMIT files), DOC, TXT, ME (`READ.ME`), FOR, COB, PAS, C, H
/// (compiler sources), BAK (ED's backup). Everything else is binary —
/// `BAS` included, because BASIC-80 saves tokenized unless told `,A`.
bool extensionMeansText(const std::string& name);

/// The host name for a CP/M file taken off a disk: `asText` adds `.TXT`,
/// which is what marks a converted file on the way back, unless the CP/M
/// extension is already TXT (`README.TXT` is not doubled). `READ.ME` →
/// `READ.ME.TXT`, `PROG.ASM` → `PROG.ASM.TXT`, `BTERM.COM` → `BTERM.COM`.
std::string hostNameForCpm(const std::string& cpmName, bool asText);

/// The inverse: the CP/M name a host file should take, and whether its name
/// marks it as converted text. A trailing `.TXT` is the marker and comes off
/// when what remains has an extension of its own (`PROG.ASM.TXT` →
/// `PROG.ASM`, text); otherwise it stays as the CP/M extension
/// (`README.TXT` → `README.TXT`, text), so a file round-trips under its own
/// name either way.
///
/// The one name that cannot round-trip: a CP/M file with NO extension
/// exported as text by override. `NOTES` → `NOTES.TXT` → `NOTES.TXT`; the
/// host name cannot say which it was.
std::string cpmNameFromHost(const std::string& hostName, bool& isText);

struct FileInfo {
    int         user = 0;
    std::string name;          // "NAME.EXT", upper case, no padding
    uint32_t    bytes = 0;     // records × 128 (CP/M 2.2 has no byte count)
    int         blocks = 0;
    bool        readOnly = false;
    bool        system = false;
};

class CpmDisk
{
public:
    /// Takes an image already in memory. False (with `error`) unless it is
    /// exactly 143 360 bytes and its directory looks like CP/M's.
    ///
    /// `order` is the extension's guess, and the directory is looked for in
    /// all three orders. A nearly empty disk reads as a valid directory in
    /// more than one: an order whose files start with a never-written record
    /// (all $E5) is set aside; if two or more remain the disk is AMBIGUOUS —
    /// it opens in `order` (or the first that fits), lists and reads, and
    /// refuses every write, which in the wrong order lands on another file's
    /// sectors. `orderKnown` (the user named it: `pom2_cpm --order`) skips
    /// the search and the ambiguity.
    bool open(std::vector<uint8_t> image, SectorOrder order, std::string& error,
              bool orderKnown = false);
    /// The order the directory was found in, and whether it is not the one
    /// `open` was given (the extension's).
    SectorOrder order() const { return order_; }
    bool orderOverridden() const { return orderOverridden_; }
    /// More than one order reads as this CP/M directory (see `open`).
    bool orderAmbiguous() const { return ambiguousOrders_ != 0; }
    /// Why writes are refused, and what settles it; empty when not ambiguous.
    std::string ambiguityNote() const;

    const std::vector<uint8_t>& image() const { return image_; }
    /// The same 140 KB laid out in another order — `.cpm` → `.dsk` for a
    /// Disk II, which only takes DOS or ProDOS order.
    std::vector<uint8_t> imageInOrder(SectorOrder order) const;

    /// Files of user areas 0-15, directory order, one entry per file.
    std::vector<FileInfo> list() const;
    int freeBlocks() const;

    /// `name` is "NAME.EXT" (case-insensitive). False when absent.
    bool readFile(int user, const std::string& name,
                  std::vector<uint8_t>& out, std::string& error) const;
    /// Creates or replaces. The data is padded with ^Z ($1A) to a whole
    /// 128-byte record, as CP/M itself does. All-or-nothing: on failure the
    /// image is unchanged.
    bool writeFile(int user, const std::string& name,
                   const std::vector<uint8_t>& data, std::string& error);
    bool removeFile(int user, const std::string& name, std::string& error);

    /// "bterm.com" → "BTERM   COM" (11 bytes). False for a name CP/M
    /// cannot hold: empty, > 8.3, or a character CCP treats as a delimiter.
    static bool toDirName(const std::string& name, std::string& out11);

    // ---- Text exchange. CP/M text is CR LF, ends at a ^Z ($1A), and is
    // stored in whole 128-byte records — CP/M 2.2 keeps no byte count, so
    // the pad IS the end marker and an exact length cannot be preserved.

    /// Host text → CP/M text: '\n', "\r\n" and a lone '\r' all become
    /// CR LF, then one ^Z ends it. `writeFile` pads the last record with ^Z
    /// as well, which is what CP/M itself leaves there.
    static std::vector<uint8_t> textToCpm(const std::vector<uint8_t>& host);
    /// CP/M text → host text: the bytes up to the first ^Z, with CR LF (and
    /// a lone CR) as '\n'. The record padding goes with it.
    static std::vector<uint8_t> textFromCpm(const std::vector<uint8_t>& cpm);

private:
    uint8_t* sector(int track, int dosSector);
    const uint8_t* sector(int track, int dosSector) const;
    void readBlock(int block, uint8_t* out1k) const;
    void writeBlock(int block, const uint8_t* in1k);
    void loadDirectory();
    void storeDirectory();
    std::vector<bool> usedBlocks() const;
    std::vector<int> entriesOf(int user, const std::string& name11) const;
    bool firstRecordNeverWritten() const;

    std::vector<uint8_t> image_;
    SectorOrder order_ = SectorOrder::Dos;
    bool orderOverridden_ = false;
    uint8_t ambiguousOrders_ = 0;   // bit per SectorOrder that also fits
    uint8_t dir_[kDirEntries][32] = {};
};

} // namespace pom2::cpmfs

#endif // POM2_CPM_DISK_FS_H

// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "CpmDiskFs.h"
#include "LegacyCatalog.h"
#include <optional>
#include <variant>

namespace pom2 {

// The two Apple II volumes without directories that Disk Commander edits in
// place: CP/M 2.2 (140 KB) and Apple Pascal. A copy of the volume is edited
// and read back; DiskFileImport::stageBlocks puts it in the image file.
//
// Paths are DiskCatalog's: "3/NAME.EXT" for a CP/M file of user 3
// ("3-unseen/NAME.EXT" for one CP/M does not see), the bare name on Pascal.
class FlatVolume {
public:
    explicit FlatVolume(cpmfs::CpmDisk disk) : disk_(std::move(disk)) {}
    // Not named "pascal": windows.h makes that word a macro.
    explicit FlatVolume(LegacyCatalog volume) : disk_(std::move(volume)) {}

    /// Why this volume takes no write; empty when it does.
    static std::string refusal(const cpmfs::CpmDisk&);
    static std::string refusal(const LegacyCatalog&);

    bool cpm() const { return std::holds_alternative<cpmfs::CpmDisk>(disk_); }
    /// The whole volume in ProDOS block order.
    std::vector<uint8_t> blocks() const;
    /// The sector order the CP/M directory was found in; none for Pascal.
    std::optional<cpmfs::SectorOrder> order() const;
    /// CP/M: whether the volume as it is now would open again in its own
    /// sector order and take a write. True for Pascal.
    bool reopens() const;
    /// No file left.
    bool empty() const;
    /// What is free, for the copy dialog.
    std::string room() const;
    /// Where a file comes from, which says what its bytes are.
    struct Source {
        std::string leaf;
        int prodosType = -1;    // a ProDOS or DOS file (DOS text already in ASCII)
        int pascalKind = -1;    // a Pascal file
        bool cpm = false;       // a CP/M file
        int user = 0;           // the CP/M user area it goes to
        bool host = false;      // a host file: the name may carry #TTAAAA
    };
    /// The path and Pascal kind a file takes here. Text files are converted to
    /// this system's text; any other file is stored byte for byte.
    bool place(Source source, std::vector<uint8_t>& data, std::string& path, uint8_t& kind,
               std::string& error) const;

    /// Creates or replaces, then reads back.
    bool write(const std::string& path, uint8_t kind, const std::vector<uint8_t>& data,
               std::string& error);
    /// The R/O and SYS bits of DiskCatalog::File::access. Nothing on Pascal.
    bool setAccess(const std::string& path, uint8_t access, std::string& error);
    bool remove(const std::string& path, std::string& error);
    /// CP/M: "NAME.EXT" keeps the user area, "4/NAME.EXT" changes it.
    bool rename(const std::string& path, const std::string& name, std::string& error);

    /// Pascal: the free blocks together (LegacyCatalog::krunchPascal).
    bool krunch(std::string& error);

    /// New empty disks, in ProDOS block order: CP/M 2.2 (140 KB) and Pascal.
    static std::vector<uint8_t> blankCpm();
    static std::vector<uint8_t> blankPascal(unsigned blocks, const std::string& name, std::string& error);

private:
    std::variant<cpmfs::CpmDisk, LegacyCatalog> disk_;
};

/// Host, ProDOS or CP/M text (any line ending) as an Apple Pascal .TEXT file.
/// False when a line does not fit a page.
bool textToPascal(const std::vector<uint8_t>& text, std::vector<uint8_t>& out, std::string& error);
/// A .TEXT file's lines, ending in '\n', the indentation codes expanded.
std::vector<uint8_t> textFromPascal(const std::vector<uint8_t>& file);

}

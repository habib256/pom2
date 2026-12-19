// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace pom2 {

// Local files only. No UI, download worker or live machine required.
struct RomInventory {
    // ─── One probed file ────────────────────────────────────────────────
    struct FileState {
        FileState() = default;
        explicit FileState(std::string candidatePath)
            : candidate(std::move(candidatePath)) {}

        std::string   candidate;    ///< As written in the probe list.
        std::string   resolved;     ///< Absolute path, empty when absent.
        std::uint64_t size = 0;
        std::uint32_t crc  = 0;
        bool          found = false;
        bool          unreadableAudio = false;
        bool          sizeOk = true;    ///< False only when a size is required.
        bool          crcKnown = false; ///< A reference CRC exists…
        bool          crcOk = false;    ///< …and it matches.
    };

    // A probe list (machine ROM for one profile, or one catalogue entry):
    // several candidates, at most one of which is the one actually used.
    struct Probe {
        std::string            group;
        std::string            name;
        std::string            note;      ///< What happens when it's absent.
        std::string            standIn;   ///< What is drawn instead of a missing character set.
        std::string            crcLabel;  ///< What the reference CRC means.
        std::string            baseDir;   ///< Optional asset root for relative labels.
        std::size_t            requiredSize = 0;
        std::vector<FileState> files;
        int                    usedIndex = -1;   ///< First that resolved.
        /// True when the winner is not the first choice — i.e. POM2 is
        /// running on a substitute (the //e Unenhanced profile falling back
        /// to the Enhanced firmware, say), which is a fidelity warning
        /// rather than an error.
        bool                   fallback = false;
        /// What absence means, for the catalogued card ROMs: "missing" alone
        /// hid whether the card still ran one level down (TODO G5-15).
        enum class Missing { Unknown, Degraded, Unavailable, Unused, Optional };
        Missing                missingEffect = Missing::Unknown;
        /// No source can download it (pom2::romImportOnly): absent, it reads
        /// "import only" and is not counted with the dumps "Download missing
        /// ROMs" would fetch — the SSI-263A parameter ROM (2026-11-29).
        bool                   importOnly = false;
    };

    std::vector<Probe> machine;   ///< Main firmware, one probe per profile.
    std::vector<Probe> charRom;   ///< Character generators, ditto.
    /// Hand-pickable locale fonts (the toolbar's character-set dropdown), from
    /// `CharRomCatalog` — a different list from the per-profile probe
    /// order above, and the only place the whole set is visible.
    std::vector<Probe> locale;
    std::vector<Probe> cards;     ///< From RomCatalog.
    /// MAME's floppy_sound sample bank under roms/floppy_samples/. Not
    /// ROMs, but the same user-supplied-asset failure mode: missing means
    /// a mechanical sound silently never plays.
    std::vector<Probe> sounds;
    std::vector<Probe> virtualII; ///< User-supplied Virtual II recordings.
    std::string        virtualIIRoot;
    std::vector<std::string> searchRoots;
    std::string        romDir;    ///< First search root that has a roms/.
    int                missingRequired = 0;
    int                missingOptional = 0;
    int                missingImportOnly = 0;   ///< absent, and no source serves them

    void scan(const std::string& virtualIIPath);
    static void scanProbe(Probe& probe, bool decodeAudio = false);

private:
    static std::uint32_t crc32File(const std::string& path,
                                   std::uint64_t& sizeOut);
};
} // namespace pom2

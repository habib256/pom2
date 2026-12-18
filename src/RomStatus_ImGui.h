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

// RomStatus_ImGui — "which ROMs do I have, which am I missing, and what
// breaks without them".
//
// A dump that is absent, mis-named or the wrong variant is the common
// failure mode — and every symptom it produces
// (a profile that boots the wrong firmware, a card that silently refuses to
// plug, a Grappler+ that prints but isn't recognised by AppleWorks) shows up
// far from the cause. This panel puts the whole picture in one window:
// every ROM POM2 probes, in probe order, resolved against the live
// ResourcePaths search roots.
//
// The panel reads the same sources as the emulated machine and audio mixer:
//   * machine firmware + character generator — read from `profileConfig()`
//     for every profile, so a new profile appears with no edit;
//   * the hand-pickable locale fonts — `CharRomCatalog.h`, the list behind
//     the toolbar's character-set dropdown (a missing one only greys a dropdown entry, so
//     this is the one place the whole set is visible);
//   * peripheral cards — `RomCatalog.h`, which mirrors the per-card probe
//     lists at their plug sites.
//   * MAME floppy samples — the bank loaded from `roms/floppy_samples/`;
//   * Virtual II recordings — `VirtualIISoundCatalog.h`, shared with the
//     loader; these are optional local audio assets, not firmware ROMs.
//
// Host-side only: it stats files and hashes bytes, touches no emulator
// state, and takes no lock. Scanning is done on demand (open / Rescan),
// not per frame — hashing a dozen ROMs is cheap but not free.

#ifndef POM2_ROM_STATUS_IMGUI_H
#define POM2_ROM_STATUS_IMGUI_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace pom2 {

class RomStatus_ImGui
{
public:
    RomStatus_ImGui() = default;
    ~RomStatus_ImGui();

    RomStatus_ImGui(const RomStatus_ImGui&)            = delete;
    RomStatus_ImGui& operator=(const RomStatus_ImGui&) = delete;

    /// Re-stat and re-hash everything. Called on first render and from the
    /// Rescan button; also worth calling after a profile switch, since the
    /// "used by the active profile" marks move.
    void rescan();

    /// Show the outcome of a ROM import (drop on the window, or the Import
    /// button) in the summary line, then rescan so the rows turn green.
    void noteImport(const std::string& summary);

    /// Called at the end of every rescan() — an import, a finished
    /// download, the Rescan button: whatever may have put a dump in roms/.
    /// The window uses it for the parts that read a ROM once, at start-up,
    /// and must take a late arrival live (the SSI 263 parameter ROM).
    void setRescanListener(std::function<void()> listener) { onRescan_ = std::move(listener); }

    /// Start "Download missing ROMs" as if its button were pressed
    /// (the first-launch offer calls it). No-op while a run is in progress
    /// and in the browser build.
    void startDownload();
    bool downloadRunning() const { return fetchRunning_.load(); }

    /// A download that has ended: its outcome, once. The window polls it every
    /// frame, so a run ends the same way with this panel shut.
    struct DownloadOutcome {
        int  saved    = 0;
        bool complete = false;   ///< nothing failed, nothing was abandoned
    };
    std::optional<DownloadOutcome> takeFinishedDownload();

    /// Add a sentence to the download's summary line.
    void appendToSummary(const std::string& text);

    /// Draw the window. `open` is the caller's show-flag (the title-bar
    /// close button clears it). `activeProfileName` is highlighted in the
    /// machine-firmware table so the user can see at a glance whether the
    /// machine they are running is on an exact dump or a fallback.
    void render(bool* open, const std::string& activeProfileName,
                const std::string& virtualIISoundPath);

private:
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

    std::vector<Probe> machine_;   ///< Main firmware, one probe per profile.
    std::vector<Probe> charRom_;   ///< Character generators, ditto.
    /// Hand-pickable locale fonts (the toolbar's character-set dropdown), from
    /// `CharRomCatalog` — a different list from the per-profile probe
    /// order above, and the only place the whole set is visible.
    std::vector<Probe> locale_;
    std::vector<Probe> cards_;     ///< From RomCatalog.
    /// MAME's floppy_sound sample bank under roms/floppy_samples/. Not
    /// ROMs, but the same user-supplied-asset failure mode: missing means
    /// a mechanical sound silently never plays.
    std::vector<Probe> sounds_;
    std::vector<Probe> virtualII_; ///< User-supplied Virtual II recordings.
    std::string        virtualIIPath_;
    std::string        virtualIIRoot_;
    std::vector<std::string> searchRoots_;
    std::string        romDir_;    ///< First search root that has a roms/.
    bool               scanned_ = false;
    int                missingRequired_ = 0;
    int                missingOptional_ = 0;
    int                missingImportOnly_ = 0;   ///< absent, and no source serves them
    std::function<void()> onRescan_;

    // RetroBIOS fetch — worker owned by this panel. The UI thread only
    // reads the atomics / the mutex-guarded line; it never calls curl.
    std::thread        fetchThread_;
    std::atomic<bool>  fetchRunning_{false};
    std::atomic<bool>  fetchJoin_{false};
    /// Raised to abandon a run in progress. The destructor sets it before
    /// joining, so quitting mid-download costs one curl poll interval instead
    /// of waiting out its 90-second `--max-time`.
    std::atomic<bool>  fetchCancel_{false};
    std::atomic<int>   fetchDone_{0};
    std::atomic<int>   fetchTotal_{0};
    std::mutex         fetchMutex_;
    std::string        fetchLine_;
    std::string        fetchSummary_;
    DownloadOutcome    fetchOutcome_;          ///< written by the worker, read after its join
    bool               outcomeReady_ = false;  ///< joined, not taken yet (UI thread)

    void   startRetroBiosFetch();
    void   pollFetchJoin();
    void   scanProbe(Probe& p, bool decodeAudio = false);
    void   renderTable(const char* id, std::vector<Probe>& rows,
                       const std::string& highlight);
    static std::uint32_t crc32File(const std::string& path,
                                   std::uint64_t& sizeOut);
};

}  // namespace pom2

#endif  // POM2_ROM_STATUS_IMGUI_H

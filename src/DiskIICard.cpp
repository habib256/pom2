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

#include "DiskIICard.h"
#include "DiskIIBootRom.h"
#include "DiskIIBootRom13.h"
#include "Block512Backing.h"
#include "FloppySoundSink.h"
#include "IWMDevice.h"
#include "Logger.h"
#include "M6502.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>

// DiskImage restates the NTSC bus clock (CpuClock.h is a layer above it).
static_assert(DiskImage::kNtscBusHz == POM2_CPU_CLOCK_HZ,
              "DiskImage::kNtscBusHz must be POM2_CPU_CLOCK_HZ");

namespace {
// ~32 CPU cycles per nibble = 4 µs bit cells × 8 bits at 1.0227 MHz. Real
// hardware varies with the LSS state, but DOS 3.3 / ProDOS only need
// average-rate accuracy because they re-sync on every D5-AA prologue.
constexpr int kCyclesPerNibble  = 32;
// The head stops at the DRIVE's range, not the image's 35 tracks (MAME
// `seek_phase_w` clamps at `(m_tracks-1)*4`, 42 tracks for floppy_525_sd);
// POM2 once parked it at track 34 and re-read it for any seek past. Cap at the last quarter-track POM2 stores (159): every WOZ TMAP slot is
// reachable (156 left 157-159 unreachable; bug hunt 2026-11-07). [D] MAME
// 164 @ b2a182f0b7; [F] the real inner stop, settled by a seek count on a
// drive. Past a .dsk's data the stream is empty: read-amplifier noise.
constexpr int kQuarterTrackMax  = DiskImage::kQuarterTracks - 1;  // 159 = track 39.75

// Apple's boot PROM (341-0027-A, "P5") and sequencer PROM (341-0028-A,
// "P6", MAME layout — the scrambled address scheme of `wozfdc.cpp
// lss_sync()`) are copyrighted dumps: they come from roms/disk2.rom and
// roms/diskii_p6.rom (SlotCardFactory, the ROM download) and are no longer
// embedded. Until loadBootRom() installs Apple's, the card boots with POM2's
// own PROM (DiskIIBootRom.h), written from the boot protocol. Without the P6,
// .dsk/.po/.nib media run the legacy gate and a WOZ goes through POM2's own
// sequencer (ownSequencerStep).

// Opt-in diagnostic — set POM2_DEBUG_DISK=1 to see one-shot lines marking
// each milestone of the Disk II boot sequence. Cheap when off (one bool
// check on hot-path reads, but only inside the diagnostic state struct's
// guard).
// Namespace-scope (not function-local) statics: a function-local static
// pays an initialisation-guard check on every call, and both of these sit
// on the per-LSS-sync path while the motor runs.
const bool g_debugDisk = []{
    const char* v = std::getenv("POM2_DEBUG_DISK");
    return v && *v && *v != '0';
}();
FILE* const g_lssTraceFile = [] {
    const std::string p = pom2::envUtf8("POM2_TRACE_LSS");
    return !p.empty() ? pom2::fopenUtf8(p, "w") : static_cast<FILE*>(nullptr);
}();
long g_lssTraceCalls = 0, g_lssTraceKept = 0;

bool debugEnabled() { return g_debugDisk; }

}  // namespace

DiskIICard::DiskIICard(int slot)
    : slot_(slot)
{
    // POM2's own boot PROM until loadBootRom() installs Apple's dump. No P6
    // until loadLssRom(): `p6RomLoaded` false keeps the legacy 32-cycle gate
    // for .dsk/.nib media.
    const pom2::DiskIIBootRomBuild prom = pom2::buildDiskIIBootRom(slot_);
    if (prom.ok) {
        bootRom = prom.rom;
        bootRomLoaded = true;
    } else {
        pom2::log().warn("Disk II", "POM2 boot PROM failed to assemble: " + prom.error);
    }
    // And its own 13-sector PROM, served while a 13-sector disk is mounted
    // until loadBootRom13() installs Apple's 341-0009 (DiskIIBootRom13.h).
    const pom2::DiskIIBootRom13Build prom13 = pom2::buildDiskIIBootRom13(slot_);
    if (prom13.ok) {
        bootRom13 = prom13.rom;
        bootRom13Loaded = true;
    } else {
        pom2::log().warn("Disk II", "POM2 13-sector boot PROM failed to assemble: " + prom13.error);
    }
}

bool DiskIICard::usingPom2BootRom() const
{
    return bootRomLoaded && bootRom == pom2::buildDiskIIBootRom(slot_).rom;
}

bool DiskIICard::loadBootRom(const std::string& path)
{
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f) {
        pom2::log().warn("Disk II", "Cannot open boot PROM: " + path);
        return false;
    }
    f.seekg(0, std::ios::end);
    const auto size = static_cast<size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    if (size != 256) {
        pom2::log().warn("Disk II",
            "Boot PROM must be 256 bytes, got " + std::to_string(size));
        return false;
    }
    f.read(reinterpret_cast<char*>(bootRom.data()), 256);
    if (!f) {
        pom2::log().warn("Disk II", "Short read on " + path);
        return false;
    }
    bootRomLoaded = true;
    pom2::log().debug("Disk II", "Boot PROM loaded: " + path);
    return true;
}

bool DiskIICard::loadLssRom(const std::string& path, bool selectBitLss)
{
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f) {
        pom2::log().info("Disk II",
            "P6 LSS PROM not found at " + path +
            " — using legacy 32-cycle gate");
        return false;
    }
    f.seekg(0, std::ios::end);
    const auto size = static_cast<size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    if (size != 256) {
        pom2::log().warn("Disk II",
            "P6 LSS PROM must be 256 bytes, got " + std::to_string(size) +
            " — using legacy 32-cycle gate");
        return false;
    }
    f.read(reinterpret_cast<char*>(p6Rom.data()), 256);
    if (!f) {
        pom2::log().warn("Disk II", "Short read on " + path);
        return false;
    }
    lssTable_ = true;
    if (!selectBitLss) return true;
    p6RomLoaded = true;
    pom2::log().debug("Disk II", "P6 LSS PROM loaded: " + path);
    return true;
}

bool DiskIICard::loadBootRom13(const std::string& path)
{
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f) return false;                      // optional — silent when absent
    f.seekg(0, std::ios::end);
    const auto size = static_cast<size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    if (size != 256) {
        pom2::log().warn("Disk II",
            "13-sector boot PROM must be 256 bytes, got " + std::to_string(size));
        return false;
    }
    f.read(reinterpret_cast<char*>(bootRom13.data()), 256);
    if (!f) return false;
    bootRom13Loaded = true;
    pom2::log().debug("Disk II", "13-sector boot PROM loaded: " + path);
    return true;
}

bool DiskIICard::loadLssRom13(const std::string& path)
{
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f) return false;                      // optional — silent when absent
    f.seekg(0, std::ios::end);
    const auto size = static_cast<size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    if (size != 256) {
        pom2::log().warn("Disk II",
            "13-sector LSS PROM must be 256 bytes, got " + std::to_string(size));
        return false;
    }
    f.read(reinterpret_cast<char*>(p6Rom13.data()), 256);
    if (!f) return false;
    p6Rom13Loaded = true;
    pom2::log().debug("Disk II", "13-sector LSS PROM loaded: " + path);
    return true;
}

// Recompute every card-wide latch that is a function of WHICH media are
// currently mounted. Called from both insertDisk and ejectDisk: these are
// properties of the mounted set, not one-way switches. Leaving them latched
// across an eject made the card keep serving the 341-0009 13-sector boot
// PROM after the 13-sector disk that selected it was removed — a 16-sector
// disk left in the other drive (or inserted into a `bootFromSlot` that
// re-reads $Cn00 before any insert) then booted against the wrong PROM.
void DiskIICard::refreshMediaDerivedState(bool warnMissing13Rom)
{
    // Active iff the P6 PROM was loaded via loadLssRom — the gating keeps
    // the legacy 32-cycle gate available for tests that pin pre-LSS
    // behaviour. Plus: any drive holding a .woz image *forces* the LSS
    // path. WOZ stores raw bit cells, which the legacy gate cannot decode;
    // without roms/diskii_p6.rom POM2's own sequencer reads and writes them
    // (ownSequencerStep).
    const bool wasBitLss = useBitLss;
    useBitLss = p6RomLoaded;
    for (int d = 0; d < kDriveCount; ++d) {
        if (images[d].isWoz()) { useBitLss = true; break; }
    }
    // 13-sector controller selection. A Disk II controller is physically
    // either 13- or 16-sector (different P5/P6 PROMs); you can't mix them
    // on one card. The boot page follows DRIVE 1, the one both PROMs boot
    // ([C] 341-0027-A $Cn35 and 341-0009 $Cn36: `LDA $C08A,X`): a 13-sector
    // disk there flips the card to the 13-sector page — Apple's 341-0009
    // when loadBootRom13() gave it, else POM2's own (DiskIIBootRom13.h). A
    // 13-sector disk in drive 2 (a MUFFIN copy) leaves drive 1's 16-sector
    // boot alone (bug hunt 2026-12-09: it hung on the 13-sector page).
    bool any13 = false;
    for (int d = 0; d < kDriveCount; ++d)
        if (images[d].isLoaded() && images[d].is13Sector()) { any13 = true; break; }
    // A 13-sector disk flips the card to the 341-0009 boot PROM at $Cn00.
    // The READ sequencer stays the 16-sector P6 (341-0028): the LSS is
    // bit-level and encoding-agnostic — it recovers the 5-and-3 nibble
    // stream (D5 AA B5 / translate5 bytes) just as well, and the 5-and-3
    // *decode* is done in software by the 341-0009 boot / DOS 3.2 RWTS.
    // (The raw 341-0010 dump doesn't drive POM2's wozfdc-port lssSync —
    // it yields zero byte-ready — whereas the 16s P6 reads 13s correctly;
    // verified by tests/dos32_boot_trace.cpp phase 0.) We force the
    // bit-level LSS on because the 341-0009 read loop is tighter than the
    // 16s-tuned legacy 32-cycle gate (which mis-frames the 5-and-3 read).
    const bool drive1Is13 = images[0].isLoaded() && images[0].is13Sector();
    serving13_ = drive1Is13 && bootRom13Loaded;
    if (warnMissing13Rom && drive1Is13 && !serving13_)
        pom2::log().warn("Disk II",
            "13-sector disk mounted but the 341-0009 boot PROM "
            "(roms/disk2_13.rom) is missing — it won't boot");
    if (any13) useBitLss = true;     // a 5-and-3 read in EITHER drive

    // Demoting to the legacy 32-cycle gate mid-spin (ejecting the only WOZ
    // when no P6 dump was loaded) hands motor control to a path that has no
    // notion of `active`: `$C0n8` would then clear `motorOn` while `active`
    // stayed MODE_ACTIVE, and a later WOZ insert would resume the LSS on a
    // drive whose motor is supposedly off. Park the sequencer instead — the
    // next motor-on re-anchors it from scratch.
    if (wasBitLss && !useBitLss && active != MODE_IDLE) {
        active          = MODE_IDLE;
        // `motorOffDelay` is KEPT. It is the one countdown both gates share
        // (advanceCycles ticks it on either), and zeroing it while the motor
        // coasted left `motorOn` true for ever — ejecting the only WOZ in
        // that second, with no P6 dump, meant a drive that never stopped
        // (bug hunt 2026-09-16).
        writePosition   = 0;
        writeLineActive = false;
        for (int d = 0; d < kDriveCount; ++d) {
            revolutionStartLssCycle[d] = kNeverRev;
            stoppedPosition[d]         = 0;   // MAME device_reset
        }
    }
}

// commitInFlightWrite: DiskIICard_Cycles.cpp.

// Flush every drive's pending write-back without ejecting. The eject and
// swap paths already do this, but process shutdown / profile switch tears
// the card down without either — a session's DOS SAVEs then died with the
// process even though the user had opted in to write-back. Guarded twice
// over inside DiskImage::saveDirty (write-back off, or a physically
// write-protected medium, is a no-op returning success).
bool DiskIICard::flushPendingWrites()
{
    bool ok = true;
    for (int d = 0; d < kDriveCount; ++d)
        if (!flushDrive(d)) ok = false;
    return ok;
}

bool DiskIICard::flushDrive(int drive)
{
    if (!validDrive(drive)) return false;
    // An eject still committing its disk (phase 2, no lock held) holds the
    // guest's writes outside the bay: a flush that found the bay empty said
    // "saved", a rebuild destroyed the card, and a failed commit then had no
    // card to put the disk back into — dropped, not rescued (bug hunt
    // 2026-12-09). Refuse until it settles, as a session load already does
    // (sessionReplacementReady).
    if (!ejecting_[drive].expired()) {
        mediaErrors[drive] = "the previous disk in this drive is still being saved — retry in a moment";
        return false;
    }
    // Fold the burst the controller is part-way through into its image
    // first: a shutdown / profile switch mid-`SAVE` then keeps a WOZ's or a
    // .nib's sector as far as it was written, as a diskette keeps it when the
    // power goes, and a sector image's track as the write found it
    // (flushOutgoingForSwap). Idempotent: the commit re-bases the burst, so
    // the second drive's call finds none.
    commitInFlightWrite();
    return flushOutgoingForSwap(drive);
}

// Phase 1 of the two-phase mount — see the header. Pure file I/O against a
// detached image: no card state is read or written, so this needs no lock.
bool DiskIICard::prepareDisk(const std::string& path, bool writeBackEnabled,
                             DiskImage& out, std::string& error,
                             const DiskImage::SectorOrder* forcedOrder)
{
    // Keep the staged image off the caller's stack. Its nibble buffers are
    // heap-backed too (STORAGE-003); the staging keeps failed reads atomic.
    auto staged = std::make_unique<DiskImage>();
    staged->setWriteBackEnabled(writeBackEnabled);
    if (!(forcedOrder ? staged->loadFile(path, *forcedOrder) : staged->loadFile(path))) {
        error = staged->getLastError();
        pom2::log().warn("Disk II", "Insert failed: " + error);
        return false;
    }
    error.clear();
    out = std::move(*staged);
    return true;
}


bool DiskIICard::beginReload(int drive, ReloadRequest& request, std::string& error) const
{
    if (!validDrive(drive) || !images[drive].isLoaded()) {
        error = "No disk in drive";
        return false;
    }
    const auto& image = images[drive];
    if (image.isSessionMedia() || image.getPath() != image.persistedPath() ||
        image.is13Sector() || image.isNib() || image.isWoz() ||
        image.fileStamp().size != DiskImage::kBytesPerImage) {
        error = "Live reload requires a file-backed, undiverted 140 KiB sector image";
        return false;
    }
    const bool iwmBusy = iwm_ && iwm_->getFloppy() == &image && !iwm_->isIdle();
    if (spinning() || iwmBusy || writeSessionOpen(drive) || image.hasPendingWriteBack()) {
        error = "Wait for the motor to stop and guest writes to finish saving";
        return false;
    }
    request = {image.getPath(), image.getSectorOrder(), image.sectorOrderForced(),
               image.mountId(), writeFlushCount};
    error.clear();
    return true;
}

bool DiskIICard::finishReload(int drive, const ReloadRequest& request, DiskImage&& prepared,
                              std::string& error)
{
    ReloadRequest current;
    if (!beginReload(drive, current, error)) return false;
    if (current.mount != request.mount || current.writes != request.writes ||
        prepared.getPath() != current.path || !prepared.isLoaded() ||
        prepared.fileStamp().size != DiskImage::kBytesPerImage || prepared.isWoz() ||
        prepared.isNib() || prepared.is13Sector() || prepared.getSectorOrder() != current.order) {
        error = "The drive changed or the replacement has different geometry or sector order";
        return false;
    }
    prepared.setFluxClockHz(motorClock_.busHz());
    prepared.setWriteBackEnabled(images[drive].isWriteBackEnabled());
    endWriteForMediaChange(drive);
    images[drive] = std::move(prepared);
    lastReadCycle_[drive] = kNeverRead;
    mediaErrors[drive].clear();
    return true;
}

bool DiskIICard::insertBlankDisk(int drive, const std::string& path)
{
    if (!insertDisk(drive, path)) return false;
    DiskImage& img = driveImage(drive);
    img.eraseSurface();
    // Say so rather than silently handing back a formatted disk: a caller
    // that asked for a blank one and got a readable medium would go looking
    // for the bug in its own format code.
    if (!img.isSurfaceBlank()) {
        pom2::log().warn("Disk II",
            "blank insert: " + path + " refused the erase (write-protected, "
            "or a WOZ — use a TMAP of $FF)");
        return false;
    }
    pom2::log().info("Disk II",
        "drive " + std::to_string(drive + 1) +
        ": unformatted diskette (no address fields) backed by " + path);
    return true;
}

bool DiskIICard::insertDisk(int drive, const std::string& path)
{
    if (drive < 0 || drive >= kDriveCount) {
        pom2::log().warn("Disk II",
            "insertDisk: invalid drive index " + std::to_string(drive));
        return false;
    }
    // Inline form: keep the historical ORDER — flush the outgoing medium
    // first, then read the new one. It matters when both are the same file
    // (re-inserting a disk the guest has written to): loading first would
    // read the pre-flush bytes and then overwrite them. installDisk() below
    // detects that collision for the two-phase callers.
    commitInFlightWrite();
    if (!flushOutgoingForSwap(drive)) return false;

    // Heap for the same stack-size reason as prepareDisk below.
    auto replacement = std::make_unique<DiskImage>();
    std::string error;
    if (!prepareDisk(path, writeBackEnabled, *replacement, error)) {
        mediaErrors[drive] = error;
        return false;
    }
    return installPreparedLocked(drive, std::move(*replacement));
}

// Flush a drive's medium before it is dropped. Returns false — and records the
// error — if the write-back could not be committed, which refuses the swap and
// leaves the dirty medium in the drive for the user to retry.
bool DiskIICard::flushOutgoingForSwap(int drive)
{
    DiskImage& img = images[drive];
    if (!img.isLoaded() || !img.hasUnsavedChanges()) return true;
    const bool preWrite = usePreWriteTracks(drive);   // DiskIICard_Cycles.cpp
    const bool saved = img.saveDirty();
    if (preWrite) keepLiveTracks(drive);              // the write may go on
    if (saved) return true;
    mediaErrors[drive] = img.getLastError();
    pom2::log().warn("Disk II", "Saving drive " + std::to_string(drive + 1) +
                                " failed: " + img.getLastError());
    return false;
}

// Phase 2 of the two-phase mount — see the header.
bool DiskIICard::installDisk(int drive, DiskImage&& prepared)
{
    if (drive < 0 || drive >= kDriveCount) {
        pom2::log().warn("Disk II",
            "installDisk: invalid drive index " + std::to_string(drive));
        return false;
    }
    if (!prepared.isLoaded()) {
        pom2::log().warn("Disk II", "installDisk: image was not prepared");
        return false;
    }
    commitInFlightWrite();

    // Same file: the prepared image was read BEFORE anything this drive
    // wrote since reached the file, so installing it would silently roll the
    // guest's writes back. Flush, then re-read under the lock. Dirty or NOT —
    // the floppy autosave can land and clear the dirty flag between phase 1
    // and here, and gating on "still dirty" then installed the pre-save
    // bytes over a file that already held the write (bug hunt 2026-09-29;
    // Block512Backing::adoptImage has always re-read any same file).
    // This is the one path where the two-phase form degrades to the inline
    // cost, and it is the rare one: re-inserting the disk already in the bay.
    DiskImage& img = images[drive];
    const bool sameFile =
        img.isLoaded() && pom2::Block512Backing::sameFile(img.getPath(), prepared.getPath());

    if (!flushOutgoingForSwap(drive)) return false;

    if (sameFile) {
        const std::string path = prepared.getPath();
        // Heap for the same stack-size reason as prepareDisk above.
        auto reread = std::make_unique<DiskImage>();
        std::string error;
        // Keep a hand-chosen sector order (STORAGE-006): the re-read would
        // otherwise sniff again and undo it.
        const DiskImage::SectorOrder order = prepared.getSectorOrder();
        if (!prepareDisk(path, writeBackEnabled, *reread, error,
                         prepared.sectorOrderForced() ? &order : nullptr)) {
            mediaErrors[drive] = error;
            return false;
        }
        prepared = std::move(*reread);
    }
    return installPreparedLocked(drive, std::move(prepared));
}

// The state mutation shared by both entry points: adopt the image and re-anchor
// every piece of controller state that depends on the medium.
bool DiskIICard::installPreparedLocked(int drive, DiskImage&& replacement)
{
    if (!ejecting_[drive].expired()) {
        mediaErrors[drive] = "the previous disk in this drive is still being "
                             "saved — retry in a moment";
        return false;
    }
    endWriteForMediaChange(drive);   // the incoming disk starts clean
    DiskImage& img = images[drive];
    img = std::move(replacement);
    lastReadCycle_[drive] = kNeverRead;
    img.setFluxClockHz(motorClock_.busHz());   // see syncFluxClock
    mediaErrors[drive].clear();
    trackPos[drive] = 0;
    // A media change is a DRIVE event, not a controller one. MAME's image
    // load never touches wozfdc state, and this used to: the sequencer
    // address, the data register, the write latch and the whole in-flight
    // burst were reset on ANY insert — so mounting a disk in drive 2 while
    // DOS wrote drive 1 cleared the WRITE bit of `address` with writeMode
    // still on, the sequencer ran read states for the rest of the burst, the
    // sector came out corrupt, and write-back then committed it (bug hunt
    // 2026-09-16). The legacy gate's nibble timer is the one piece tied to
    // the medium under the head, so it follows the active drive only.
    if (drive == activeDrive) cycleAccum = 0;
    refreshMediaDerivedState(/*warnMissing13Rom=*/true);
    // Re-anchor the bit-level LSS clock to "now". If the controller was
    // already spinning (active != MODE_IDLE) over an empty drive, lssCycle
    // was frozen until 2026-12-04 (lssSync() now steps an empty drive too,
    // stepEmptyDrive, so this resync is a guard) —
    // while cpuCycleTotal kept growing. Without this resync the first $C0EC
    // read after insertion runs the lssSync catch-up `while (lssCycle <
    // cyclesLimit)` loop for millions of PROM-lookup iterations, freezing
    // the emulator for seconds. Mirrors what lssStart() does on motor-on.
    if (active != MODE_IDLE) {
        lssCycle = cpuCycleTotal * 2;
    } else if (useBitLss && motorOn) {
        // Legacy-spun motor promoted into the LSS state machine: before
        // the FIRST insert useBitLss is false, so a guest $C0E9 went
        // through the legacy branch — motorOn=true but active stays
        // MODE_IDLE. insertDisk then flips useBitLss on (P6 PROM present)
        // and the two machines disagree: the boot PROM polls $C0EC while
        // the LSS never runs, and the legacy motor can no longer be
        // switched off through the LSS path. Mirror control() case 0x9's
        // MODE_IDLE branch instead of stranding the state.
        // A legacy motor already coasting down stays coasting: promoting it
        // to MODE_ACTIVE let the shared countdown clear `motorOn` while the
        // LSS kept running, and the next $C0E9 then did nothing (bug hunt
        // 2026-09-16).
        active = (motorOffDelay > 0) ? MODE_DELAY : MODE_ACTIVE;
        lssStart();
    }
    // No click here. A user mount goes through MediaMount / StorageCoordinator,
    // which plays the Virtual ][ lid recording when that bank is selected.
    // Auto-restore of the previous-session disk path calls insertDisk
    // during MainWindow construction; a thunk on every startup would be
    // the wrong sound, and the MAME bank has never clicked a 5.25" insert.
    pushIwmFloppy();
    return true;
}

std::shared_ptr<DiskImage> DiskIICard::takeEjectWriteBack(int drive)
{
    if (drive < 0 || drive >= kDriveCount) return nullptr;
    // Fold the burst the controller is part-way through into the image BEFORE
    // lifting it out, or `img.eject()` wipes tracks[] and writeFraming[] with
    // ~30 buffered transitions and a partly framed nibble in them. Then the
    // write ends here, the disk leaving with what a diskette pulled out keeps
    // (a sector image: the track as the write found it; DiskIICard_Cycles.cpp).
    commitInFlightWrite();
    (void)usePreWriteTracks(drive);
    endWriteForMediaChange(drive);
    DiskImage& img = images[drive];
    std::shared_ptr<DiskImage> pending;
    if (img.isLoaded() && img.hasUnsavedChanges()) {
        // Transfer the image into the pending commit. The heap-backed
        // nibble buffers move by ownership transfer, without copying their
        // 228 KiB while the controller lock is held.
        pending = std::make_shared<DiskImage>();
        *pending = std::move(img);
        ejecting_[drive] = pending;          // the drive is reserved until it is gone
    }
    img.eject();
    lastReadCycle_[drive] = kNeverRead;
    mediaErrors[drive].clear();
    trackPos[drive] = 0;
    // `writeLatch` is the CPU's last byte on the data bus, not a property of
    // the disk: resetting it here corrupted a write the legacy gate was
    // clocking out on the OTHER drive (bug hunt 2026-09-16).
    // The 13-sector PROM selection and the WOZ-forced LSS path are functions
    // of what is mounted RIGHT NOW — removing the disk that selected them has
    // to un-select them, or the card keeps answering $Cn00 out of the
    // 341-0009 13-sector boot PROM with no 13-sector disk in sight.
    refreshMediaDerivedState(/*warnMissing13Rom=*/false);
    // No click here — symmetric with insertDisk; UI / CLI sites fire
    // their own click when the user triggers the eject.
    pushIwmFloppy();
    return pending;
}

bool DiskIICard::commitEjectWriteBack(DiskImage& pending, std::string& error)
{
    if (pending.saveDirty()) return true;
    error = pending.getLastError();
    if (error.empty()) error = "save-on-eject failed";
    pom2::log().warn("Disk II", "Save-on-eject failed: " + error);
    return false;
}

bool DiskIICard::restoreEjected(int drive, std::shared_ptr<DiskImage> pending)
{
    if (drive < 0 || drive >= kDriveCount || !pending) return false;
    // The reservation ends here, whatever happens next: this IS the payload
    // coming back (the caller's handle is about to go).
    ejecting_[drive].reset();
    if (images[drive].isLoaded()) return false;   // bay refilled meanwhile
    const std::string err = pending->getLastError();
    // installPreparedLocked re-anchors the LSS exactly as an insert does, and
    // clears mediaErrors — so the error that caused the retry is re-applied
    // after it, or the panel would show a silently reverted disk and no
    // explanation of why the eject did not take.
    if (!installPreparedLocked(drive, std::move(*pending))) return false;
    mediaErrors[drive] = err;
    return true;
}

bool DiskIICard::ejectDisk(int drive)
{
    if (drive < 0 || drive >= kDriveCount) return false;
    // Composed from the three-step form so there is ONE copy of the eject
    // logic — the same shape `Block512Backing::saveDirty` has. The phases are
    // simply not separated in time here.
    std::shared_ptr<DiskImage> pending = takeEjectWriteBack(drive);
    if (!pending) return true;             // empty bay, or nothing to save
    std::string error;
    if (commitEjectWriteBack(*pending, error)) return true;
    // Preserve dirty media so the user can retry — what the pre-split inline
    // path did by never ejecting on a failed save.
    (void)restoreEjected(drive, std::move(pending));
    mediaErrors[drive] = error;
    return false;
}

uint8_t DiskIICard::slotRomRead(uint8_t low8)
{
    if (debugEnabled() && !trace.sawSlotRom) {
        trace.sawSlotRom = true;
        char buf[64];
        std::snprintf(buf, sizeof(buf),
            "PROM entered (first slot ROM read at offset $%02X)", low8);
        pom2::log().info("Disk II", buf);
    }
    return (serving13_ ? bootRom13 : bootRom)[low8];
}

void DiskIICard::dumpRecentReads(size_t maxEntries) const
{
    const size_t n = std::min(readLog_.size(), maxEntries);
    if (n == 0) {
        std::fprintf(stderr, "DiskII read log: empty (set POM2_DEBUG_DISK_READS=1)\n");
        return;
    }
    std::fprintf(stderr, "DiskII recent $C0EC reads (last %zu of %zu):\n",
                 n, readLog_.size());
    const size_t start = (readLog_.size() > n) ? (readLog_.size() - n) : 0;
    for (size_t i = start; i < readLog_.size(); ++i) {
        const auto& e = readLog_[i];
        std::fprintf(stderr, "  [%4zu] cycle=%llu qt=%2u data=$%02X\n",
                     i,
                     static_cast<unsigned long long>(e.cycle),
                     unsigned(e.qt), unsigned(e.data));
    }
}

void DiskIICard::onReset()
{
    // [B] Sather, Understanding the Apple II (1983), page images (archive.org
    //     `utaii`, jp2 members _0240-_0242): Table 9.1 note 1 (p. 9-11),
    //     "RESET' forces all switches off" — phases, drives off, DRIVE 1
    //     selected, Q6 and Q7 low; and p. 9-13, RESET "causes the delay timer
    //     to clear and turns off the drive almost immediately" — no 556
    //     coast. Apple drawing 050-0005-01 (page image) and Sather Fig. 9.8
    //     agree: RES (slot pin 31) is the 74LS259 C2's R (pin 15) and the
    //     556 D2 delay half's RESET (pin 10). So MOTOR ON falls at once and
    //     the sequencer clears (clearSequencerFlipFlops). The data register
    //     is on neither net: the drawing says it keeps its byte, and POM2
    //     still zeroes it, as at enable (lssStart says why).
    // [D] AppleWin Disk.cpp:1797-1830 @ d3c98bae (ResetSwitches) and MAME
    //     wozfdc.cpp diskii_fdc_device::device_reset @ f34f0250 (floppy0)
    //     agree on the switches; MAME also zeroes the data register (its
    //     reset is power-on as well). POM2 kept the selected drive until
    //     2026-12-04.
    // [B] IWM Specification rev 19 (1982-09-24) p. 7 / p. 8 (OCR): "All
    //     eight state bits are reset to 0 by /RESET low", "All eight mode
    //     bits are reset to 0 by /RESET low"; Apple IIc Technical Reference
    //     2nd ed. (1987) Table 11-14 p. 326, IWM pin 23: /RESET "places all
    //     IWM outputs in their inactive state and sets all state and mode
    //     register bits to 0" — on the //c's IWM: phases off, drive 1,
    //     Q6 = Q7 = 0, the enables inactive at once (no coast), which is
    //     what this does; and mode 0, which only onIwmReset (hard reset)
    //     does — this keeps iwmMode. Table 11-15 p. 327-328: on the //c+ the
    //     IWM's /RESET is the MIG's latched IWMRES* output, not the bus
    //     RESET directly.
    // [F] How the plain //c wires IWM pin 23 (its schematic not read), so
    //     whether a soft RESET clears the mode there. Settled by: the //c
    //     schematic, or bit 2 read back after Ctrl-Reset on a real //c.
    lastReadCycle_.fill(kNeverRead);
    // What the head laid down before RESET stays on the disk: the burst
    // first, then the cut write keeps its sector (DiskIICard_Cycles.cpp).
    commitInFlightWrite();
    if (writeSessionOpen(activeDrive)) cutPreWrite(activeDrive);
    // The sound source silences its spin loop only on motor(false): a
    // Ctrl-Reset mid-read used to leave the hum looping for the session.
    if (motorOn && sound_)
        sound_->motor(false, images[activeDrive].isLoaded());
    motorOn   = false;
    motorOffDelay = 0;
    writeMode = false;
    loadMode  = false;
    phaseOn   = {};
    drivePhases_ = {};
    cycleAccum = 0;
    dataLatch  = 0;
    byteReady  = false;
    active    = MODE_IDLE;
    activeDrive = 0;
    // The sequencer as MOTOR ON low leaves it: state 0, no pulse (bit 4
    // high), Q6/Q7 low; the data register zeroed (see above), so QA 0.
    // lssCycle survives; the next motor-on re-anchors it.
    lssData = 0;
    clearSequencerFlipFlops();
    writePosition    = 0;
    // Both drives stopped: MAME `mon_w(true)` (anchor = never).
    revolutionStartLssCycle[0] = kNeverRev;
    revolutionStartLssCycle[1] = kNeverRev;
    stoppedPosition[0] = stoppedPosition[1] = 0;   // MAME device_reset
    trace = {};
    // Head positions and trackPos are NOT reset: the head stays where it
    // is, and the boot PROM recalibrates against track 0 anyway.
    pushIwmFloppy();   // the drive selected may have changed
}

void DiskIICard::seekPhaseW(int phases)
{
    // Verbatim port of MAME `floppy_image_device::seek_phase_w` — looks
    // at the *full* 4-bit phase mask and drops the head into the well
    // of whichever 1- or 2-magnet pattern is energized, with motion
    // capped at ±4 quarter-tracks per call. This replaces the prior
    // edge-detection model, which only stepped on rising edges and
    // missed sub-half-track positions used by Copy II Plus's analyzer
    // and by quarter-track copy protection schemes.
    //
    // Phase-mask -> well position (8 wells per "phase cycle"; each cycle
    // covers 2 tracks of head travel — 4 quarter-tracks per track):
    //   0x1 -> 0   0x3 -> 1   0x2 -> 2   0x6 -> 3
    //   0x4 -> 4   0xC -> 5   0x8 -> 6   0x9 -> 7
    // Anything else (no magnet, opposing magnets like 0x5 / 0xA, or 3+
    // simultaneously) leaves the head where it was.
    static constexpr int reqPosTable[16] = {
        -1, /*0x0 idle*/
         0, /*0x1*/
         2, /*0x2*/
         1, /*0x3*/
         4, /*0x4*/
        -1, /*0x5 opposing 0+2*/
         3, /*0x6*/
        -1, /*0x7 three magnets*/
         6, /*0x8*/
         7, /*0x9*/
        -1, /*0xA opposing 1+3*/
        -1, /*0xB three magnets*/
         5, /*0xC*/
        -1, /*0xD three magnets*/
        -1, /*0xE three magnets*/
        -1, /*0xF all four*/
    };
    drivePhases_[activeDrive] = static_cast<uint8_t>(phases & 0xF);
    const int req = reqPosTable[phases & 0xF];
    if (req < 0) {
        // ── The one deliberate divergence from MAME here ──────────────────
        // MAME moves the head the instant a pattern is energised. A real
        // stepper needs milliseconds to travel, and a pair of OPPOSING
        // magnets pulls the rotor both ways at once. So a step whose
        // opposite magnet comes on within a fraction of a millisecond never
        // happened on iron: the rotor had not left, and now it is held.
        //
        // The //c's SmartPort firmware does exactly that on every call: its
        // bus-addressing routine (bank 1, $CA80) raises PH1 and, four CPU
        // cycles later, PH3 — the addressing pattern, not a seek. While the
        // internal drive's motor was still coasting from ProDOS's last read,
        // POM2 moved that head two quarter-tracks, and ProDOS's next seek
        // landed a track short and had to re-seek (bug hunt 2026-09-16).
        // No seek energises opposing magnets, and none holds a phase for
        // under a quarter of a millisecond, so nothing else is affected.
        const int mask = phases & 0xF;
        if ((mask == 0x5 || mask == 0xA) && lastStep_.drive == activeDrive &&
            headQuarterTrack[activeDrive] == lastStep_.to &&
            cpuCycleTotal - lastStep_.cycle < kStepperResponseCycles) {
            headQuarterTrack[activeDrive] = lastStep_.from;
            carryAngleAcrossStep(activeDrive, lastStep_.to, lastStep_.from);
            lastStep_ = PendingStep{};      // and it never clicked
            pushIwmFloppy();
            return;
        }
        confirmLastStep();
        return;
    }
    confirmLastStep();                      // the previous step stands

    // Move only the active drive's head. The phase magnets are wired to
    // the controller; only the selected drive's stepper responds.
    int& head = headQuarterTrack[activeDrive];
    const int cur = head;
    // Opposite-phase pattern (e.g. cur in well 0 and req=4): head sits
    // between two opposing magnets and doesn't move.
    if (((cur ^ req) & 7) == 4) return;

    int next = (cur & ~7) | req;
    if (next < cur - 4) next += 8;
    else if (next > cur + 4) next -= 8;
    // Pulled below track 0: the carriage is against its stop, and the pulse
    // is heard — the rattle of a recalibration (FloppySoundSink::bump). Only
    // that stop: nothing a guest does drives the head against the inner one.
    if (next < 0 && sound_) sound_->bump(cpuCycleTotal);
    next = std::clamp(next, 0, kQuarterTrackMax);
    const bool moved = (next != cur);
    head = next;
    if (moved) carryAngleAcrossStep(activeDrive, cur, next);
    // One mechanical "click" per quarter-track of head travel. DOS 3.3
    // does a 4-phase sweep (~4 step pulses per track); fast-seeking
    // utilities issue these back-to-back, which trips the audio source's
    // gap-< 100 ms classifier into seek mode automatically. We pass
    // `cpuCycleTotal` (emulated cycles) so the audio thread can measure
    // step cadence in emulated time — wall-clock measurement breaks
    // under disk turbo (all 80 phase-sweep steps land in one audio
    // buffer when the CPU runs ~60× real-time).
    // The click waits for the step to stand (see the top of this function);
    // `confirmLastStep` sends it, stamped with the cycle the step began.
    if (moved) {
        lastStep_ = PendingStep{ cpuCycleTotal, activeDrive, cur, next, sound_ != nullptr };
        notePreWriteStep();   // a write carried onto this track (DiskIICard_Cycles.cpp)
        pushIwmFloppy();
    }
}

void DiskIICard::confirmLastStep()
{
    if (lastStep_.click && sound_) sound_->step(lastStep_.to / 4, lastStep_.cycle);
    lastStep_ = PendingStep{};
}

void DiskIICard::pushIwmFloppy()
{
    // Mirror 5.25-inch image/head changes into the on-board IWM. POM2
    // construct, not a port: see the note on `iwm_` in DiskIICard.h —
    // upstream never pushes the floppy on a head step.
    // The //c+ forwards IWM switches to this shadow
    // too: setFloppy clears sony_, even for an empty Disk II drive. Do not
    // steal the MIG-selected Sony source. The hub releases it when firmware
    // selects 5.25-inch hardware; only then may this mirror rebind the IWM.
    if (!iwm_ || iwm_->getSony35()) return;
    DiskImage* img = images[activeDrive].isLoaded()
        ? &images[activeDrive] : nullptr;
    iwm_->setFloppy(img, headQuarterTrack[activeDrive]);
}

// ─── Rewind / snapshot ──────────────────────────────────────────────────────
// Serialize the controller's volatile runtime state: the head position and
// motion magnets, the motor, the selected drive, the LSS sequencer + data
// register, and the rotational timing anchors. The PROMs are excluded (same
// on the restored machine).
//
// v4 also carries the mid-write splice buffer (`writeBuffer`/`writePosition`/
// `writeStartTime`/`writeLineActive`). `lssCycle` was already saved, so a
// rewind landing inside a sector write used to resume with the timing anchor
// restored but the accumulated flux edges gone: the burst flushed short and
// left a hole in the sector, which reached the .dsk once write-back committed.
//
// v2 also appends the writable media (nibble track buffers) for loaded,
// non-write-protected, non-WOZ disks, so disk WRITES are undone on a rewind.
// Read-only / WOZ / empty drives cost one flag byte; the rewind delta codec
// keeps the media near-zero until a track is actually written. Blob is
// self-describing (magic + version) so a foreign card on this slot ignores it.
namespace {
constexpr uint8_t kDiskIISnapVersion = 6;   // v6: write framing (DiskIICard_Session.cpp)

// FNV-1a 64 of the image path — the media identity stamped next to each
// captured track buffer (v3). Restoring a media snapshot onto a drive
// that now holds a DIFFERENT image (user swapped disks after the ring
// frame was recorded) copied disk A's tracks + dirty flags into the
// DiskImage bound to disk B's path, and the next saveDirty() then wrote
// A's contents into B's file. The WOZ-swap case was already guarded; the
// non-WOZ↔non-WOZ swap needs the identity check.
uint64_t mediaIdentityHash(const std::string& path)
{
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : path) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}
}

void DiskIICard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    auto u8  = [&](uint8_t v)  { out.push_back(v); };
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i))); };
    auto u64 = [&](uint64_t v) { for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i))); };

    u8('D'); u8('2'); u8('S'); u8('1'); u8(kDiskIISnapVersion);  // 'D2S1' magic + ver
    u32(static_cast<uint32_t>(activeDrive));
    u8(static_cast<uint8_t>(active));
    u8(motorOn ? 1 : 0);
    u32(static_cast<uint32_t>(motorOffDelay));
    u8(writeMode ? 1 : 0);
    u8(loadMode ? 1 : 0);
    u8(iwmMode);
    u8(iwmWhd);
    u8(writeBackEnabled ? 1 : 0);
    u8(writeLatch);
    for (bool ph : phaseOn) u8(ph ? 1 : 0);
    for (int d = 0; d < kDriveCount; ++d) u32(static_cast<uint32_t>(headQuarterTrack[d]));
    for (int d = 0; d < kDriveCount; ++d) u32(static_cast<uint32_t>(trackPos[d]));
    u32(static_cast<uint32_t>(cycleAccum));
    u8(dataLatch);
    u8(byteReady ? 1 : 0);
    u8(serving13_ ? 1 : 0);
    u8(useBitLss ? 1 : 0);
    u8(address);
    u8(lssData);
    u64(lssCycle);
    u64(cpuCycleTotal);
    for (int d = 0; d < kDriveCount; ++d) u64(static_cast<uint64_t>(revolutionStartLssCycle[d]));
    for (int d = 0; d < kDriveCount; ++d) u64(static_cast<uint64_t>(stoppedPosition[d]));

    // v2: writable media — undoes disk writes on a rewind. Gated so read-only
    // / WOZ / empty drives append only the 1-byte present flag.
    for (int d = 0; d < kDriveCount; ++d) {
        // Physical WP (not the write-back toggle) is what inhibits the
        // in-memory track write — capture whenever the medium can actually be
        // mutated at runtime. WOZ keeps its writes in a different store.
        const bool cap = images[d].isLoaded() &&
                         !images[d].isFileWriteProtected() && !images[d].isWoz();
        u8(cap ? 1 : 0);
        if (cap) {
            u64(mediaIdentityHash(images[d].getPath()));   // v3 identity
            images[d].appendMediaSnapshot(out);
        }
    }

    // v4: the in-flight write burst. Variable-length — an idle controller
    // (the common case) costs 13 bytes, a full burst 269.
    const int wp = (writePosition < 0) ? 0
                 : (writePosition > kWriteBufferSize ? kWriteBufferSize : writePosition);
    u32(static_cast<uint32_t>(wp));
    u8(writeLineActive ? 1 : 0);
    u64(static_cast<uint64_t>(writeStartTime));
    for (int i = 0; i < wp; ++i) u64(static_cast<uint64_t>(writeBuffer[i]));

    // v5: POM2's own sequencer (no P6) — the cycles to its next bit
    // decision, a pulse seen in the current cell, a 1 held aside. Without
    // them a restore mid-read re-timed on the next pulse and the guest saw
    // different nibbles than the machine it was saved from.
    u8(static_cast<uint8_t>(seqCount_));
    u8(static_cast<uint8_t>((seqSeen_ ? 1 : 0) | (seqPending_ ? 2 : 0) |
                            (seqWriteBit_ ? 4 : 0)));
    appendFramingTail(out);
}

void DiskIICard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    // Fixed layout, so a single up-front length check guards every read.
    // The size lives in the header (kSnapFixedBytes) because
    // `appendSessionState` needs the same number.
    constexpr std::size_t kTotal = kSnapFixedBytes;
    if (len < kTotal) return;
    if (data[0] != 'D' || data[1] != '2' || data[2] != 'S' || data[3] != '1') return;
    const uint8_t version = data[4];
    if (version < 1 || version > kDiskIISnapVersion) return;

    // v2 appends one capture flag per drive and, when set, a fixed-size
    // writable-media image. Validate the whole tail before restoring the
    // controller or drive 1; a torn drive-2 tail otherwise left a hybrid.
    if (version >= 2) {
        // v3 prefixes each captured media block with an 8-byte identity
        // hash of the image path it was taken from.
        const std::size_t perCap = DiskImage::kMediaSnapshotBytes +
                                   (version >= 3 ? 8 : 0);
        std::size_t q = kTotal;
        for (int d = 0; d < kDriveCount; ++d) {
            if (q >= len) return;
            const uint8_t cap = data[q++];
            if (cap) {
                if (perCap > len - q) return;
                q += perCap;
            }
        }
        // v4 write-burst tail: header, then `count` 8-byte flux stamps.
        if (version >= 4) {
            if (len - q < 4 + 1 + 8) return;
            uint32_t wp = 0;
            for (int i = 0; i < 4; ++i) wp |= static_cast<uint32_t>(data[q + i]) << (8 * i);
            if (wp > static_cast<uint32_t>(kWriteBufferSize)) return;
            q += 4 + 1 + 8;
            if (static_cast<std::size_t>(wp) * 8 > len - q) return;
            q += static_cast<std::size_t>(wp) * 8;
            if (version >= 5 && len - q < 2) return;
            if (version >= 6 && !framingTailFits(data + q + 2, len - q - 2)) return;
        }
    }

    std::size_t p = 5;
    auto g8  = [&]() -> uint8_t  { return data[p++]; };
    auto g32 = [&]() -> uint32_t { uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(data[p++]) << (8 * i); return v; };
    auto g64 = [&]() -> uint64_t { uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(data[p++]) << (8 * i); return v; };

    // A step still inside its cancel window belongs to the timeline being
    // left: confirmed later, it clicked with a stamp from that abandoned
    // future (rewind) or from another machine (session load). Not part of
    // the blob, so a capture inside the window loses the cancel — rare.
    lastStep_ = PendingStep{};
    const uint64_t cardTimeBefore = cpuCycleTotal;   // keepPreWriteAcrossRestore
    activeDrive   = static_cast<int>(g32());
    if (activeDrive < 0 || activeDrive >= kDriveCount) activeDrive = 0;  // index guard
    active        = static_cast<ActiveMode>(g8());
    if (active < MODE_IDLE || active > MODE_DELAY) active = MODE_IDLE;
    motorOn       = g8() != 0;
    motorOffDelay = static_cast<int>(g32());
    writeMode     = g8() != 0;
    loadMode      = g8() != 0;
    iwmMode       = g8();
    iwmWhd        = g8();
    // Propagate through setWriteBackEnabled so the per-drive DiskImages
    // stay in lock-step with the card flag (their isWriteProtected()
    // folds the toggle into the WP sense the LSS feeds RWTS, and
    // saveDirty() gates on it). A raw member restore left the images on
    // their pre-restore setting — e.g. a snapshot taken with write-back
    // ON restored into a session that started with it OFF made every
    // disk read back write-protected until the user re-toggled.
    setWriteBackEnabled(g8() != 0);
    writeLatch    = g8();
    for (auto& ph : phaseOn) ph = g8() != 0;
    for (int d = 0; d < kDriveCount; ++d) headQuarterTrack[d] = static_cast<int>(g32());
    for (int d = 0; d < kDriveCount; ++d) trackPos[d] = static_cast<int>(g32());
    cycleAccum    = static_cast<int>(g32());
    for (int d = 0; d < kDriveCount; ++d) {
        if (headQuarterTrack[d] < 0 ||
            headQuarterTrack[d] >= DiskImage::kQuarterTracks)
            headQuarterTrack[d] = 0;
        if (trackPos[d] < 0 || trackPos[d] >= DiskImage::kNibblesPerTrack)
            trackPos[d] = 0;
    }
    if (cycleAccum < 0 || cycleAccum >= kCyclesPerNibble) cycleAccum = 0;
    dataLatch     = g8();
    byteReady     = g8() != 0;
    serving13_    = g8() != 0;
    useBitLss     = g8() != 0;
    address       = g8();
    lssData       = g8();
    lssCycle      = g64();
    cpuCycleTotal = g64();
    lastReadCycle_.fill(kNeverRead);
    for (int d = 0; d < kDriveCount; ++d) revolutionStartLssCycle[d] = static_cast<int64_t>(g64());
    for (int d = 0; d < kDriveCount; ++d) stoppedPosition[d] = static_cast<int64_t>(g64());

    // v2: per-drive writable media (present-flag byte, then the track buffers
    // when set). Only applied if the live drive actually holds a disk.
    bool mediaApplied[kDriveCount] = {};
    if (version >= 2) {
        for (int d = 0; d < kDriveCount; ++d) {
            const uint8_t cap = g8();
            if (cap) {
                // Mirror the CAPTURE predicate: media snapshots are taken
                // only for non-WOZ writable images, so applying one onto a
                // drive that NOW holds a WOZ (user swapped disks after the
                // ring frame was recorded) wiped the WOZ's canonical bit
                // streams with the old disk's decoded tracks.
                bool apply = images[d].isLoaded() && !images[d].isWoz();
                if (version >= 3) {
                    // v3: the media snapshot names the image it was taken
                    // from — never apply it to a different disk. Without
                    // this, swap A→B then rewind past the swap copied A's
                    // tracks into the image bound to B's path, and the
                    // next saveDirty() overwrote B's FILE with A's data.
                    const uint64_t want = g64();
                    if (apply &&
                        mediaIdentityHash(images[d].getPath()) != want) {
                        apply = false;
                        pom2::log().warn("DiskII",
                            "rewind media snapshot skipped: drive " +
                            std::to_string(d) +
                            " holds a different disk than the one recorded");
                    }
                }
                if ((mediaApplied[d] = apply))
                    images[d].loadMediaSnapshot(data + p, DiskImage::kMediaSnapshotBytes);
                p += DiskImage::kMediaSnapshotBytes;
            }
        }
    }

    // v4: the in-flight write burst. Bounds were validated above.
    if (version >= 4) {
        const int wp = static_cast<int>(g32());
        writeLineActive = g8() != 0;
        writeStartTime  = static_cast<int64_t>(g64());
        writePosition   = (wp < 0 || wp > kWriteBufferSize) ? 0 : wp;
        for (int i = 0; i < writePosition; ++i)
            writeBuffer[i] = static_cast<int64_t>(g64());
    } else {
        // Pre-v4 blobs carry no burst; start the restored controller from a
        // clean splice rather than from whatever the live card had mid-write.
        writePosition   = 0;
        writeLineActive = false;
        writeStartTime  = writeMode ? static_cast<int64_t>(lssCycle) : 0;
    }

    // v5: POM2's own sequencer. Older blobs start it fresh: it re-times on
    // the next pulse.
    if (version >= 5) {
        seqCount_ = g8();
        if (seqCount_ > 8) seqCount_ = 0;
        const uint8_t flags = g8();
        seqSeen_     = (flags & 1) != 0;
        seqPending_  = (flags & 2) != 0;
        seqWriteBit_ = (flags & 4) != 0;
    } else {
        seqCount_ = 0;
        seqSeen_ = seqPending_ = seqWriteBit_ = false;
    }
    loadFramingTail(version >= 6 ? data + p : nullptr, version >= 6 ? len - p : 0, mediaApplied);

    // The motor flag is a member, but the floppy sound device holds its own
    // spin state — restoring `motorOn` silently left the spindle sample
    // running after a rewind onto a stopped drive (or mute on a spinning
    // one). Re-drive it through the same call the live transitions use.
    if (sound_) sound_->motor(motorOn, images[activeDrive].isLoaded());

    // Not in the blob: what the selected drive last received is the latch
    // itself when the controller is enabled; the other drive is assumed idle.
    keepPreWriteAcrossRestore(cardTimeBefore);   // once the tracks are back
    drivePhases_ = {};
    if (useBitLss ? active != MODE_IDLE : motorOn.load()) {
        uint8_t mask = 0;
        for (int i = 0; i < 4; ++i) if (phaseOn[i]) mask |= static_cast<uint8_t>(1 << i);
        drivePhases_[activeDrive] = mask;
    }

    // Re-point the IWM at the restored head position so the //c+ data path
    // and the restored LSS agree on the current track.
    pushIwmFloppy();
}

void DiskIICard::legacyAdvance(int cycles)
{
    DiskImage& img = images[activeDrive];
    int& pos       = trackPos[activeDrive];
    // Legacy 32-cycle gate operates on whole-track nibble buffers
    // (.dsk/.do/.po/.nib formats only — WOZ disks force the LSS path
    // via `useBitLss=true` on insert). Quarter-track granularity isn't
    // meaningful on the legacy gate; snap to the whole track the head
    // sits over (DiskImage::wholeTrackOf).
    const int track = DiskImage::wholeTrackOf(headQuarterTrack[activeDrive]);
    cycleAccum += cycles;
    while (cycleAccum >= kCyclesPerNibble) {
        cycleAccum -= kCyclesPerNibble;
        pos = (pos + 1) % DiskImage::kNibblesPerTrack;
        if (writeMode && motorOffDelay <= 0) {
            // Write the most-recently-latched nibble onto the track.
            // Real hardware streams bits through the LSS shift register;
            // we model one nibble per ~32 CPU cycles, matching the read
            // pacing. The CPU latches the next nibble via a soft-switch
            // store (see deviceSelectWrite). Honour writeBackEnabled
            // symmetrically with the LSS path — the user toggle off
            // must keep host files intact regardless of which gate is
            // active. During the 556 motor-off COAST the gate serves
            // READS only (that is what RWTS's spin check needs): before
            // the coast existed a motor-off stopped everything at once,
            // and letting a stale write-mode flag spray nibbles through
            // the window regressed `iic_external_smartport` case E — the
            // //c+ IWM forwarding leaves the shadow Disk II in write
            // mode while the 3.5" boots, and its 5.25" must take ZERO
            // flux from that traffic.
            // Between two tracks: not stored (DiskImage::betweenTracks).
            if (DiskImage::betweenTracks(headQuarterTrack[activeDrive])) {
                img.noteBetweenTracksWrite();
            } else if (writeBackEnabled && !writingInhibited()) {   // phase 1: see there
                img.writeNibbleAt(track, pos, writeLatch);
                ++writeFlushCount;
            }
        } else {
            const uint8_t n = img.nibbleAt(track, pos);
            // $00 is not a nibble the head can read — every legal GCR byte
            // has bit 7 set, so a $00 slot means there is NO FLUX under the
            // head there: unwritten surface, which is what a diskette that
            // has never been formatted is made of (DiskImage::eraseSurface).
            // Handing $00 to the CPU makes `LDA $C08C,X / BPL -3` spin
            // forever, because bit 7 never comes up — RWTS cannot even reach
            // its retry counter, so a blank disk HANGS the guest instead of
            // answering I/O ERROR. The LSS path has answered this since
            // 2026-09-07 (`advanceNoise`, and the weak-zone train in
            // getNextTransition); the legacy gate had not, and a harness that
            // loads the boot PROM without `roms/diskii_p6.rom` runs the
            // legacy gate — which is how a2filecmd's format bench hit it
            // (2026-09-16). The read amplifier over unmagnetised surface
            // makes noise on real hardware, so serve noise.
            dataLatch = (n != 0x00) ? n : legacyNoiseNibble();
            byteReady = true;
        }
    }
}

// The legacy gate's half of `advanceNoise`: one pseudo-random byte, high bit
// set as on every byte the drive ever hands the CPU. Hashed from the CPU
// cycle cursor rather than drawn from a PRNG member, for the reason spelled
// out there — no hidden generator state to serialise, so a REWIND reads the
// same surface the same way.
uint8_t DiskIICard::legacyNoiseNibble() const
{
    uint64_t h = (cpuCycleTotal / kCyclesPerNibble) * 0x9E3779B97F4A7C15ull;
    h ^= h >> 29;
    h *= 0xBF58476D1CE4E5B9ull;
    h ^= h >> 32;
    return static_cast<uint8_t>(static_cast<uint8_t>(h) | 0x80);
}

// MAME `wozfdc_device::lss_start` — called when the motor goes from idle to
// MODE_ACTIVE (not from MODE_DELAY: through the coast MOTOR ON stays high).
//
// The sequencer starts as MOTOR ON low left it (clearSequencerFlipFlops,
// DiskIICard_Sequencer.cpp, which has the wiring): state 0, no pulse,
// Q6 and Q7 as latched — and, unlike the card, a zeroed data register.
// [B] Apple drawing 050-0005-01 and Sather Fig. 9.8 (p. 9-12), page images:
//     the 74LS259 C2's Q6/Q7 (pins 11/12) ARE the P6's A2/A3 (pins 3/4) —
//     latches that follow the CPU whether a drive is enabled or not; Sather
//     p. 9-14 (OCR) names them the $C08C/$C08D and $C08E/$C08F switches.
//     [D] MAME wozfdc.cpp:346-355 @ f34f0250 clears them here (`address &=
//     ~0x0e`) while mode_load/mode_write stay set, and POM2 did until
//     2026-12-04: a Q7 set with the drive off left the P6 running READ
//     states with the write gate open, and the state bit it watches laid a
//     periodic garbage pattern on the disk (bug hunt 2026-12-04).
// [B] The same two page images, and Sather p. 9-13 item 2 (page image):
//     "DRIVES OFF forces the control flip-flops to clear" — the 74LS174
//     A3's six, whose R (pin 1) is MOTOR ON. MAME keeps the state bits
//     here; POM2 has started from state 0 since 2026-12-05.
//     Two deliberate divergences from the grade-D source, on grade-B ones:
//     do not align them back.
// KNOWN DIVERGENCE FROM THE CARD, kept: the data register is zeroed here,
// as MAME does. [B] Sather p. 9-13 item 4 (page image), "DRIVES OFF forces
// the data register to hold its present state", and the drawing (the
// 74LS323's clock gated by MOTOR ON, its CLR a sequencer command) say it
// keeps its byte into the enable. Holding it was tried on 2026-12-05: every
// disk test passed but the corpus's deater-hectic (a .dsk, Apple's P6), whose
// two raster frames moved — the demo runs, its disk timing shifts a few
// cycles. Recorded frames are not re-recorded without the owner, so the hold
// waits for that decision (docs/backlog/validation.md, VALIDATION-008). On
// an IWM host (the //c) MAME iwm.cpp @ mame0289 also zeroes it on entering
// read mode — [F], no IWM document read for it.
//
// This also models MAME's `floppy_image_device::mon_w(false)` for the
// currently-selected drive: its revolution RESUMES at the angle it stopped
// at (`stoppedPosition`, below), which is what a real spindle does.
// [D] MAME `bc9aec5a` (2026-10-03) — TAKEN (a first attempt on 2026-11-01
// was reverted: `docs/audits/parite-floppy-2026-11-01.md`, constat 1).
// The other drive (if any) keeps whatever `revolutionStartLssCycle` it
// had — MAME never touches an idle drive's revolution state from the
// controller side.
void DiskIICard::lssStart()
{
    DiskImage& img = images[activeDrive];
    lssCycle        = cpuCycleTotal * 2;
    lssData         = 0;                // the known divergence above
    clearSequencerFlipFlops();          // also WR DATA low (writeLineActive)
    writePosition   = 0;
    writeStartTime  = writeMode ? static_cast<int64_t>(lssCycle) : 0;
    // Resume at the stopped angle. Guarded: early in a boot `lssCycle` can
    // be smaller than the remembered position, and a negative anchor reads
    // as `kNeverRev` (-1) — "never spun".
    revolutionStartLssCycle[activeDrive] =
        (static_cast<int64_t>(lssCycle) >= stoppedPosition[activeDrive])
            ? static_cast<int64_t>(lssCycle) - stoppedPosition[activeDrive]
            : static_cast<int64_t>(lssCycle);
    if (writeMode && img.isLoaded()) {
        img.setWriteSplice(headQuarterTrack[activeDrive], writeStartTime);
    }
}

// Read-amplifier noise: what the LSS shifts in when nothing on the surface
// is modulating the head. Two callers — an empty drive, and a LOADED disk
// whose current quarter-track carries no flux at all (a WOZ TMAP $FF entry,
// a track past 34, an unformatted half-track under a nibble scanner). Both
// used to differ: the empty drive got this, the blank track got kFluxNever
// and PULSE that never fired, so `LDA $C08C,X / BPL` spun forever on the
// same wire that the empty-drive fix already rescued. MAME reaches the same
// place from the other end — `floppy_image_device::cache_weakness_setup`
// flags a cell buffer of one entry or less as weak and serves hash-drawn
// blips ([D] MAME floppy.cpp:1158-1200 @ mame0289).
// [F] A BYTE-level stand-in (about 56 % ones), not the WOZ 2.1 reference's
//     30 % bit stream that a weak zone gets. Settled by: feeding the
//     sequencer a 30 % pulse train here too.
void DiskIICard::advanceNoise(uint64_t extraCycles)
{
    // One pseudo-random byte per 8 bit cells (4 us each → 64 LSS cycles),
    // high bit set as on every byte the LSS ever hands the CPU. Derived
    // from the cycle cursor by hash rather than from a PRNG member: no
    // hidden generator state to serialise, so REWIND reproduces the byte
    // exactly (RewindBuffer captures with includeSlots=true and restores
    // this cursor). A FILE save-state does NOT — it captures with
    // includeSlots=false, so no slot section is written and the cursor keeps
    // its free-running value across a load. Nothing here makes that worse
    // (the rest of the LSS timing is equally unrestored), but do not read
    // the hash as a promise of save-state determinism.
    const uint64_t target = cpuCycleTotal * 2 + extraCycles;
    if (target > lssCycle) {
        uint64_t h = (target / 64) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
        h *= 0xBF58476D1CE4E5B9ull;
        h ^= h >> 32;
        lssData = static_cast<uint8_t>(static_cast<uint8_t>(h) | 0x80);
        // Inside the test: the sequencer clock never goes back (it used to).
        lssCycle = target;
    }
}

// MAME `wozfdc_device::lss_sync(extra_cycles)`, plus POM2's anchor roll, the
// flux-less noise and the empty drive (below). The LSS
// runs at 2× CPU clock; one PROM lookup per LSS cycle. We catch up from
// the persistent `lssCycle` counter to a target derived from the CPU
// total, optionally with an `extra` LSS-cycle bump to model the read-
// pipe latency on $C0nC reads. PULSE is set for exactly one LSS cycle
// when the head crosses a flux transition, fed from
// DiskImage::getNextTransition (the flux model port).
// [A] Scope on a real Disk II (S. Champailler, Accurapple diskii/
//     capture_ls174_and_p6_1.csv @ 69f45f3): the P6 sees a 0.482 us pulse,
//     one LSS cycle, on all 13 transitions (MC3470: 1.026 us; LS174 cuts it).
//     Its 1.12-1.51 us delay is uniform, unobservable, not modelled.
void DiskIICard::lssSync(uint64_t extraCycles)
{
    // [B] Sather p. 9-13 (page image, archive.org `utaii` jp2 _0242): "DRIVES
    //     OFF forces the data register to hold its present state." Apple
    //     drawing 050-0005-01: MOTOR ON gates the 74LS323's clock (74LS132
    //     A2 pin 2) — no edge, no shift, no load (clearSequencerFlipFlops).
    if (active == MODE_IDLE) return;
    DiskImage& img = images[activeDrive];
    if (!img.isLoaded()) {
        // Empty drive — or, for drive 2 on a one-drive machine, an absent
        // one. Freezing `lssData` here HUNG THE MACHINE: the universal
        // "wait for a nibble" idiom is `LDA $C08C,X / BPL -3`, and a data
        // register that never changes keeps bit 7 clear forever, so the
        // guest never even reaches the timeout counter that follows its
        // own loop. Ultima V's "Save Music Configuration" does exactly
        // this at $D407 — it targets drive 2, where the BRITANNIA disk
        // belongs — and POM2 froze there on any WOZ. The legacy nibble
        // gate never had the bug: `deviceSelectRead` returns $FF for an
        // empty drive, which is why the same game errors out cleanly from
        // a .dsk and hangs from a .woz.
        //
        // With no disk there is no flux, so the sequencer runs on with no
        // read pulse (stepEmptyDrive). That is not a freeze: a byte in
        // progress is shifted on until bit 7 comes up, and there the
        // register holds — so `LDA $C08C,X / BPL` exits and the guest
        // reaches its own timeout, while a register that does not change is
        // what software reads as "no disk turning".
        // Pinned by tests/diskii_empty_drive_test.cpp.
        stepEmptyDrive(extraCycles);
        return;
    }

    // Quarter-track index drives every LSS-side image access — WOZ
    // images expose a distinct flux stream per quarter-track (Spiradisc
    // / RWTS18 / Locksmith protections rely on this); non-WOZ aliases
    // four quarter-tracks per whole-track inside DiskImage.
    const int qt = headQuarterTrack[activeDrive];

    // MAME passes `cycles_to_time(cycles - 1)` to `get_next_transition`, but
    // that's NOT a "look one cycle into the past" — it's compensating for
    // MAME's `cycles_to_time` ⇄ `time_to_cycles` round-trip having a +1
    // LSS-tick offset baked into both halves (see `time_to_cycles` body in
    // `wozfdc.cpp` line 331). In MAME's reference frame, `cycles_to_time(c)`
    // returns a time *strictly after* the floppy-stored time of the event at
    // MAME cycle c — so passing `c-1` finds the event at c (or later), never
    // at c-1.
    //
    // Our port stores flux events as raw LSS-cycle indexes (`cell*8 + 4` per
    // `expandTrackFlux`), so we don't need — and must not apply — the
    // compensation. Pass `lssCycle` directly: `getNextTransition` has
    // lower-bound semantics, returning the event at lssCycle if there is
    // one and the next one otherwise.
    //
    // Subtracting 1 here was a misapplied transcription of MAME's compensation.
    // It made `getNextTransition` return the *previous* event (the one we
    // just processed) whenever lssSync re-entered at `prev_nextFluxDown`.
    // The loop then computed `cyclesNextTrans = cyclesLimit` (since both
    // `lssCycle < nextFlux` and `lssCycle < nextFluxDown` were false for a
    // past event), ran the inner loop straight to cyclesLimit, and silently
    // skipped every flux event in the open interval (prev_event, cyclesLimit].
    // The skipped events were dropped permanently — the next call's
    // `getNextTransition` rolled past them too. With ~1.0227 MHz CPU and
    // ~125 KB/s read rate, that worked out to lost cells under sustained
    // reads, surfacing as DOS / ProDOS I/O errors and RWTS retries on real
    // disks even though the boot-prologue smoke test (which only validates
    // a single D5 AA 96 match in a 5-revolution scan) couldn't see it.
    //
    // Pinned by `tests/diskii_lss_smoke_test.cpp::testFullSectorReadback`
    // (added with this fix).
    // Roll the revolution anchor forward to the CURRENT revolution before
    // anyone reduces against it. `find_position` is `(t - anchor) mod
    // period`, and POM2's period is NOT MAME's fixed `m_rev_time`: a non-WOZ
    // track's period is its PADDED cell count (`expandTrackBits` adds 2 cells
    // per sync $FF), so every write that lays a new sync run down moves it.
    // With the anchor left where motor-on put it, `t - anchor` is tens of
    // revolutions by then and a period that shifts by dP drags every later
    // angular position by revolutions x dP — measured at ~42 nibbles of jump
    // across a 66-nibble gap during a DOS 3.3 INIT, which dropped the data
    // field on top of the address field it had just written and made
    // formatting a disk impossible (bug hunt #7). Re-anchoring by WHOLE
    // periods leaves the angle untouched while the period holds, and keeps
    // `t - anchor` inside one revolution so a later period change cannot act
    // on it retroactively. Read back by the write flushes below and by
    // `control()` case 0xE, which pick the corrected anchor up.
    int64_t revStart = revolutionStartLssCycle[activeDrive];
    {
        const int per = img.trackPeriod(qt);
        if (revStart >= 0 && per > 0
            && static_cast<int64_t>(lssCycle) - revStart >= per) {
            revStart += ((static_cast<int64_t>(lssCycle) - revStart) / per) * per;
            revolutionStartLssCycle[activeDrive] = revStart;
        }
    }
    int64_t nextFlux = img.getNextTransition(qt,
                          static_cast<int64_t>(lssCycle), revStart);
    int64_t nextFluxDown = (nextFlux != DiskImage::kFluxNever)
                              ? nextFlux + 1
                              : DiskImage::kFluxNever;

    // A loaded disk whose current quarter-track carries NO flux at all —
    // `getNextTransition` answers kFluxNever only for that. PULSE would then
    // never fire, the sequencer would shift in nothing but zeros, bit 7 of
    // `lssData` would never come up, and `LDA $C08C,X / BPL -3` would spin
    // forever: the exact hang the empty-drive path above was fixed for, one
    // step further in (WOZ TMAP $FF, tracks past 34, half-tracks a nibble
    // scanner walks onto). The head is over a spinning surface either way, so
    // it gets the same read-amplifier noise. READ side only: a blank track is
    // precisely what a format writes to, and the write walker below is happy
    // with no transitions to cross.
    //
    // And READ-MODE only: Q6 low. With Q6 high the guest is not reading data
    // at all, it is sensing write-protect (`LDA $C08D,X / LDA $C08E,X / BMI`),
    // and the sequencer's shift-right state puts the WP line into bit 7
    // (MAME `wozfdc.cpp` case 0xa/0xe). Noise there has bit 7 SET on every
    // byte, so a writable blank disk read as protected and DOS 3.3 refused to
    // INIT it — on every machine with slots, where the //c's $C0nE status
    // hook is off; the hook answered the sense itself and hid it (bug hunt
    // 2026-09-16). With no flux the sequencer simply never sees a pulse.
    if (nextFlux == DiskImage::kFluxNever && !writeMode && !loadMode) {
        advanceNoise(extraCycles);
        return;
    }

    // DIAGNOSTIC (POM2_TRACE_LSS=path): sampled LSS state to see whether
    // lssCycle / nextFlux / qt advance during a stuck read. Every 80th
    // call, capped, so the window spans the whole boot.
    if (g_lssTraceFile) {
        FILE* const lf = g_lssTraceFile;
        long& lc = g_lssTraceCalls;
        long& kept = g_lssTraceKept;
        if ((lc++ % 80) == 0 && kept < 4000) {
            std::fprintf(lf,
                "cyc=%llu lss=%lld qt=%d rev=%lld nextFlux=%lld nflen=%d data=%02X\n",
                static_cast<unsigned long long>(cpuCycleTotal),
                static_cast<long long>(lssCycle), qt,
                static_cast<long long>(revStart),
                static_cast<long long>(nextFlux),
                static_cast<int>(img.fluxEvents(qt).size()), lssData);
            ++kept;
        }
    }

    // Initial PULSE state: address bit 4 low for the LSS-cycle range
    // [nextFlux, nextFluxDown), high otherwise. (MAME: `if(cycles >= cycles_next_flux && cycles < cycles_next_flux_down) address &= ~0x10; else address |= 0x10;`)
    if (static_cast<int64_t>(lssCycle) >= nextFlux
        && static_cast<int64_t>(lssCycle) < nextFluxDown) {
        address = static_cast<uint8_t>(address & ~0x10);
    } else {
        address = static_cast<uint8_t>(address | 0x10);
    }

    const uint64_t cyclesLimit = cpuCycleTotal * 2 + extraCycles;
    if (lssCycle > cyclesLimit) return;        // safety: never go back

    while (lssCycle < cyclesLimit) {
        // Advance to the next "transition" — either the catch-up limit,
        // the next flux rising edge, or the falling edge after it.
        int64_t cyclesNextTrans = static_cast<int64_t>(cyclesLimit);
        if (cyclesNextTrans > nextFlux
            && static_cast<int64_t>(lssCycle) < nextFlux) {
            cyclesNextTrans = nextFlux;
        }
        if (cyclesNextTrans > nextFluxDown
            && static_cast<int64_t>(lssCycle) < nextFluxDown) {
            cyclesNextTrans = nextFluxDown;
        }

        while (static_cast<int64_t>(lssCycle) < cyclesNextTrans) {
            if (!lssTable_) {                // no P6: POM2's own sequencer
                ownSequencerStep(img, qt, revStart);
                ++lssCycle;
                continue;
            }
            const uint8_t op = p6Rom[address];

            // Write side: edge-detect on WRITE_DATA (= address bit 7).
            // Each toggle becomes one flux event in the splice buffer,
            // timestamped at the current LSS cycle. When the buffer
            // approaches its 32-entry capacity, pre-emptively flush via
            // image.writeFlux so we never miss a transition.
            if (writeMode) {
                const bool prev = writeLineActive;
                const bool curr = (address & 0x80) != 0;
                if (prev != curr) {
                    writeLineActive = curr;
                    if (writePosition < kWriteBufferSize) {
                        writeBuffer[writePosition++] =
                            static_cast<int64_t>(lssCycle);
                    }
                } else if (writePosition >= 30) {
                    const int64_t now = static_cast<int64_t>(lssCycle);
                    if (writeBackEnabled && !writingInhibited()) {
                        // Pass the drive's revolution anchor — MAME's
                        // write_flux maps the window through the same
                        // find_position(m_revolution_start_time) the
                        // read side uses (floppy.cpp ~:1050-1125), so
                        // the splice must share getNextTransition's
                        // anchor or it lands at the wrong angle.
                        img.writeFlux(qt, writeStartTime, now,
                                      writePosition, writeBuffer, revStart);
                        ++writeFlushCount;
                    }
                    writeStartTime = now;
                    writePosition  = 0;
                }
            }

            applyLssOp(op);
            ++lssCycle;
        }

        // Cross the flux transition. PULSE goes low at nextFlux and
        // high again at nextFluxDown; advance the flux cursor when we
        // exit the high region.
        if (static_cast<int64_t>(lssCycle) == nextFlux) {
            address = static_cast<uint8_t>(address & ~0x10);
        } else if (static_cast<int64_t>(lssCycle) == nextFluxDown) {
            address = static_cast<uint8_t>(address | 0x10);
            nextFlux = img.getNextTransition(qt,
                          static_cast<int64_t>(lssCycle), revStart);
            nextFluxDown = (nextFlux != DiskImage::kFluxNever)
                               ? nextFlux + 1
                               : DiskImage::kFluxNever;
        }
    }

    if (debugEnabled() && (lssData & 0x80) && !trace.sawFirstNibble) {
        trace.sawFirstNibble = true;
        char buf[96];
        std::snprintf(buf, sizeof(buf),
            "first GCR nibble served: $%02X (LSS, qt %d / track %d)",
            lssData, qt, qt / 4);
        pom2::log().info("Disk II", buf);
    }
}

// MAME `wozfdc_device::control()` cases 0xa/0xb — drive_select switch.
// With the motor active, mon_w(true) goes to the old drive (commit the
// writes, remember the angle, anchor = never) and mon_w(false) to the new
// one, which resumes at the angle IT stopped at — MAME bc9aec5a (2026-10-03,
// later than mame0289; master floppy.cpp:850-882). POM2's model:
//   1. Flush the write window to the OLD drive's track, on its own anchor.
//   2. OLD drive: angle remembered, `revolutionStartLssCycle` = kNeverRev.
//      `lssCycle` keeps running, as MAME's `cycles` does.
//   3. NEW drive: anchored at `lssCycle - stoppedPosition[new]`.
//   4. The write cursor re-based, so a write that survives the swap
//      (Q7 high across it) splices onto the new drive at the right cycle.
//   5. PULSE cleared: the old drive's pending pulse no longer applies.
// [D] MAME wozfdc.cpp:264-291 @ f34f0250 (cases 0xa/0xb), floppy.cpp:809
//     (mon_w) @ f34f0250 — before the stopped-angle change.
void DiskIICard::selectDrive(int newDrive)
{
    if (newDrive == activeDrive) return;
    const int oldDrive = activeDrive;
    if (active != MODE_IDLE) {
        // Flush in-flight writes to OLD drive (mon_w(true) → commit_image).
        DiskImage& oldImg = images[oldDrive];
        if (writeMode && oldImg.isLoaded() && writeBackEnabled   // a WOZ: an erase too
            && (writePosition > 0 || oldImg.isWoz()) && !writingInhibited()) {
            // Anchored on the OLD drive's revolution start (read before
            // it's reset to kNeverRev below) — same anchor its reads used.
            oldImg.writeFlux(headQuarterTrack[oldDrive],
                             writeStartTime,
                             static_cast<int64_t>(lssCycle),
                             writePosition, writeBuffer,
                             revolutionStartLssCycle[oldDrive]);
            ++writeFlushCount;
        }
        writePosition   = 0;
        // `writeLineActive` stays: it is the controller's write flip-flop,
        // not the drive's, and MAME's drive select (`control()` $A/$B) does
        // not touch it. Clearing it turned the next cell of a burst that
        // continues on the new drive into a transition that never happened
        // — the same one-bit inversion commitInFlightWrite had.

        // OLD drive: mon_w(true) — angle remembered, anchor cleared (see
        // rememberStoppedPosition; the swap used to skip the remembering).
        rememberStoppedPosition(oldDrive);
        revolutionStartLssCycle[oldDrive] = kNeverRev;

        // Switch drives. Do NOT reset `lssCycle` — MAME's `cycles` keeps
        // running continuously across the swap (`a3_update_drive_sel`
        // calls `lss_sync()` but never touches the controller's clock).
        activeDrive = newDrive;
        // NEW drive: mon_w(false), resumed at its stopped angle (lssStart).
        revolutionStartLssCycle[newDrive] =
            (static_cast<int64_t>(lssCycle) >= stoppedPosition[newDrive])
                ? static_cast<int64_t>(lssCycle) - stoppedPosition[newDrive]
                : static_cast<int64_t>(lssCycle);   // see lssStart
        address  = static_cast<uint8_t>(address | 0x10);   // PULSE = no pulse
        writeStartTime = writeMode ? static_cast<int64_t>(lssCycle) : 0;
        if (writeMode && images[newDrive].isLoaded()) {
            images[newDrive].setWriteSplice(
                headQuarterTrack[newDrive], writeStartTime);
        }
    } else {
        // Motor off — no mon_w transition to model. Just remember the
        // selection for the next motor-on event.
        activeDrive = newDrive;
    }
    notePreWriteSelect(oldDrive);   // Q7 high: the write goes on here (DiskIICard_Cycles.cpp)
    if (useBitLss ? active != MODE_IDLE : motorOn.load()) iwmSelectsDrive();
    pushIwmFloppy();
}

void DiskIICard::iwmSelectsDrive()
{
    if (!iwmHost_) return;
    int mask = 0;
    for (int i = 0; i < 4; ++i) if (phaseOn[i]) mask |= (1 << i);
    seekPhaseW(mask);
}

// MAME `wozfdc_device::control(offset)` — verbatim port. Only POM2-
// specific bits: we lack the F9334 phaselatch device, so we expand the
// `m_phaselatch->write_bit(phase, on)` path inline (sets phaseOn[i] and
// invokes seekPhaseW with the resulting 4-bit mask).
void DiskIICard::control(int offset)
{
    if (offset < 8) {
        const int  phase = offset >> 1;
        const bool on    = (offset & 1) != 0;
        // A stepper pulse can move the head, and every flush site reads the
        // head's quarter-track at flush time: a burst (or, since 2026-12-04,
        // an empty window) open across a step landed on the track the head
        // ARRIVED at. Commit first, BEFORE `phaseOn` changes (so
        // `writingInhibited()` sees the pre-step magnets) and before the
        // head moves (commitInFlightWrite, DiskIICard_Cycles.cpp).
        if (active && writeMode) commitInFlightWrite(/*evenEmpty=*/true);
        phaseOn[phase]   = on;
        int mask = 0;
        for (int i = 0; i < 4; ++i) if (phaseOn[i]) mask |= (1 << i);
        if (active) seekPhaseW(mask);
        return;
    }

    switch (offset) {
        case 0x8:
            if (active == MODE_ACTIVE) {
                motorOffDelay = motorOffCycles();   // the 556 1.136 s, the IWM 1.172 s
                active = MODE_DELAY;
                if (iwmTimerOff()) stopSpindle();   // IWM mode bit 2: no timer
            }
            break;
        case 0x9:
            switch (active) {
                case MODE_IDLE:
                    motorOn = true;
                    active  = MODE_ACTIVE;
                    iwmSelectsDrive();
                    // UNCONDITIONAL, as in MAME (`wozfdc.cpp` case 0x9:
                    // `if(floppy) lss_start();`). There `floppy` is the
                    // selected DRIVE — a device that exists whether or not a
                    // disk is in it — and POM2 always has both drives. This
                    // used to read `if (images[activeDrive].isLoaded())`,
                    // i.e. "if the selected drive has MEDIA", which skipped
                    // the sequencer reset whenever the motor came on over an
                    // empty drive. The //c walks straight into that: its
                    // SmartPort firmware leaves drive 2 (the rear port)
                    // selected after every transaction, and ProDOS's Disk II
                    // driver turns the motor on BEFORE it re-selects drive
                    // 1 ($D05F then $D065). Drive 1 then ran on a sequencer
                    // state lssStart would have cleared, its presence check
                    // failed, and a read after a SmartPort write answered
                    // $28 NO DEVICE CONNECTED (a2filecmd, 2026-09-16).
                    // lssStart's one media-dependent step — the write
                    // splice — is already guarded on isLoaded() inside it.
                    lssStart();
                    if (sound_) sound_->motor(true, images[activeDrive].isLoaded());
                    if (debugEnabled() && !trace.sawMotorOn) {
                        trace.sawMotorOn = true;
                        char buf[96];
                        std::snprintf(buf, sizeof(buf),
                            "motor ON (drive %d, head at quarter-track %d, disk %s)",
                            activeDrive + 1,
                            headQuarterTrack[activeDrive],
                            images[activeDrive].isLoaded() ? "loaded" : "MISSING");
                        pom2::log().info("Disk II", buf);
                    }
                    break;
                case MODE_DELAY:
                    active        = MODE_ACTIVE;
                    motorOffDelay = 0;
                    motorOn       = true;
                    break;
                case MODE_ACTIVE:
                    break;
            }
            break;
        case 0xa:
            // Drive 1 / drive 2 select: MAME wozfdc.cpp:264-291 @ f34f0250.
            // `selectDrive()` models both halves of the swap (each drive
            // keeps its own angle; drive 2 once read at the shared lssCycle
            // modulo its period, which no swap does).
            selectDrive(0);
            break;
        case 0xb:
            selectDrive(1);
            break;
        case 0xc:
            if (loadMode) {
                if (active) address = static_cast<uint8_t>(address & ~0x04);
                loadMode = false;
            }
            break;
        case 0xd:
            if (!loadMode) {
                if (active) address = static_cast<uint8_t>(address | 0x04);
                loadMode = true;
            }
            break;
        case 0xe:
            if (writeMode) {
                if (active) address = static_cast<uint8_t>(address & ~0x08);
                writeMode = false;
                // MAME: `floppy->write_flux(write_start_time, now,
                // write_position, write_buffer);` — splice the in-flight
                // events into the track on Q7 falling edge.
                DiskImage& img = images[activeDrive];   // a WOZ: an erase too
                if (active && img.isLoaded() && writeBackEnabled
                    && (writePosition > 0 || img.isWoz()) && !writingInhibited()) {
                    // Same revolution anchor as the read path (MAME
                    // write_flux → find_position, floppy.cpp ~:1050-1125).
                    img.writeFlux(headQuarterTrack[activeDrive],
                                  writeStartTime,
                                  static_cast<int64_t>(lssCycle),
                                  writePosition, writeBuffer,
                                  revolutionStartLssCycle[activeDrive]);
                    ++writeFlushCount;
                }
                writePosition = 0;
            }
            break;
        case 0xf:
            if (!writeMode) {
                // `active` is true through the one-second coast, so the write
                // head can be armed with the motor latch already off. That is
                // the Disk II's analog card, and it is ALSO the IWM this card
                // stands in for on a //c:
                // [B] IWM Device Specification rev 19 (Apple, 1982-09-24),
                //     p. 7 — "The combination of L7 and Motor-On and
                //     /underrun enables /WRREQ low"; p. 8 — "Motor-On is
                //     synonomous with either /ENBL1 or /ENBL2 being low",
                //     held low "about 1 second after the LMotor-On state bit
                //     is reset to zero".
                // [D] MAME iwm.cpp @ mame0289 gates its write state on the
                //     LMotor-On BIT instead (and so does POM2's port of it,
                //     IWMDevice.cpp, which only matters for 3.5" media). Do
                //     not "align" this on it. The //c firmware never arms a
                //     write in that window: `iic_diskii_after_smartport`
                //     counts the bursts across a read-only copy — zero.
                if (active) {
                    address = static_cast<uint8_t>(address | 0x08);
                    writeStartTime = static_cast<int64_t>(lssCycle);
                    writePosition  = 0;
                    DiskImage& img = images[activeDrive];
                    if (img.isLoaded()) {
                        img.setWriteSplice(headQuarterTrack[activeDrive],
                                           writeStartTime);
                    }
                }
                notePreWriteTrack();
                writeMode = true;
            }
            break;
        default: break;
    }
}


void DiskIICard::switchAccess(uint8_t low4)
{
    if (debugEnabled() && !trace.sawDevSelect) {
        trace.sawDevSelect = true;
        char buf[64];
        std::snprintf(buf, sizeof(buf),
            "first soft switch hit (low4=$%X)", low4);
        pom2::log().info("Disk II", buf);
    }

    if (!useBitLss) {
        // Legacy gate behaviour — preserved verbatim from pre-MAME-port
        // code so disk_boot_smoke / dos33_save_smoke / prodos_save tests
        // (which don't load the P6 ROM) keep their pinned semantics.
        if (low4 < 8) {
            const int  phase = low4 >> 1;
            const bool on    = (low4 & 1) != 0;
            phaseOn[phase]   = on;
            int mask = 0;
            for (int i = 0; i < 4; ++i) if (phaseOn[i]) mask |= (1 << i);
            // The magnets are powered through the drive-enable line, as in
            // the bit-LSS `control()` (`if (active) seekPhaseW`): a phase
            // toggled with the motor off moves nothing. The legacy gate used
            // to step anyway (bug hunt 2026-09-16).
            if (motorOn) seekPhaseW(mask);
            return;
        }
        switch (low4) {
            case 0x8:
                // The controller's 556 one-shot keeps the spindle driven for
                // ~1 s after a motor-off — the same MODE_DELAY the bit-LSS
                // path ports from MAME (`control()` case 0x8). The legacy
                // gate used to stop the drive INSTANTLY, and that is what
                // made every headless RWTS call pay the full one-second
                // motor-on wait: RWTS decides "the disk is spinning" by
                // reading $C08C repeatedly BEFORE it re-asserts $C0E9, and a
                // frozen $FF latch fails the check on every sector (DOS 3.3
                // took ~115 s of machine time to boot to the prompt).
                // `motorOn` stays true through the window — the nibble gate
                // keeps turning — and the countdown in advanceCycles() stops
                // the drive (and fires the spin-down sound) when it expires.
                if (motorOn && motorOffDelay <= 0) {
                    motorOffDelay = motorOffCycles();   // the 556 1.136 s, the IWM 1.172 s
                    if (iwmTimerOff()) stopSpindle();   // IWM mode bit 2: no timer
                }
                break;
            case 0x9:
                if (!motorOn) {
                    cycleAccum = 0;
                    motorOn = true;
                    iwmSelectsDrive();
                    if (sound_) sound_->motor(true, images[activeDrive].isLoaded());
                    if (debugEnabled() && !trace.sawMotorOn) {
                        trace.sawMotorOn = true;
                        char buf[96];
                        std::snprintf(buf, sizeof(buf),
                            "motor ON (drive %d, head at quarter-track %d, disk %s)",
                            activeDrive + 1,
                            headQuarterTrack[activeDrive],
                            images[activeDrive].isLoaded() ? "loaded" : "MISSING");
                        pom2::log().info("Disk II", buf);
                    }
                }
                motorOn = true;
                motorOffDelay = 0;
                break;
            // $C0nA / $C0nB: drive_select. Both code paths (LSS and
            // legacy gate) honour the same activeDrive so the legacy
            // tests can exercise drive 2 too. The legacy 32-cycle gate
            // doesn't model a per-drive flux phase, so the mon_w
            // transition is a near-no-op here — selectDrive() still
            // flushes any pending write buffer (defence in depth, even
            // though the legacy path doesn't populate it).
            case 0xA: selectDrive(0); break;
            case 0xB: selectDrive(1); break;
            case 0xC: loadMode  = false; break;
            case 0xD: loadMode  = true;  break;
            case 0xE: writeMode = false; break;
            case 0xF: if (!writeMode) notePreWriteTrack(); writeMode = true; break;
            default: break;
        }
        return;
    }

    // MAME path: control() handles every soft-switch effect.
    control(low4);
}

// ─── Sub-instruction cycle accuracy ────────────────────────────────────
//
// MMIO accesses from the 6502 happen at a specific cycle within the
// instruction (e.g. `LDA $C0EC`'s data fetch is the 4th of 4 cycles).
// MAME's `m6502.cpp` is a per-cycle state machine — its `wozfdc_device`
// observes each access at the precise sub-instruction time.
//
// POM2's M6502 batches the whole instruction's cycles into a single
// `memory->advanceCycles(N)` after `executeOpcode` returns; during
// execution, `cpuCycleTotal` reflects the START of the instruction. For
// stock DOS / ProDOS RWTS the difference is invisible — the LSS lands
// the same nibbles either way. But cycle-precise copy protections that
// time their reads against the LSS state ARE off by a few cycles.
//
// The fix is to query `cpu->getCurrentInstructionCycles()` at the
// access point: that's the count of cycles already elapsed within the
// current instruction (e.g. 3 at the data fetch of `LDA abs`). We
// temporarily inflate `cpuCycleTotal` by this delta during the access,
// run `lssSync` against the inflated value, and restore on the way out
// (so the post-instruction `advanceCycles(N)` accounts for the right
// total). The RAII guard below makes this exception-safe and keeps the
// save/restore out of every code path of `deviceSelectRead/Write`.
//
// Mid-instruction inflation pattern:
//   cpuCycleTotal_before_inst = X
//   in deviceSelectRead: cpuCycleTotal += subCycles  (X + 3 for LDA $C0EC)
//                        lssSync(0) catches LSS to 2*(X+3)
//                        lssSync(1) catches to 2*(X+3) + 1
//                        cpuCycleTotal restored to X (RAII dtor)
//   after instruction: advanceCycles(4) → cpuCycleTotal = X + 4
//                      lssSync(0) catches LSS to 2*(X+4) = 2*(X+3) + 2
//
// Net: LSS runs 8 cycles per instruction (same as before), but the data
// register is sampled at the correct sub-cycle within the instruction.
struct SubInstructionScope
{
    uint64_t& target;
    uint64_t saved;
    SubInstructionScope(uint64_t& counter, uint64_t add)
        : target(counter), saved(counter) { target += add; }
    ~SubInstructionScope() { target = saved; }
};

uint8_t DiskIICard::deviceSelectRead(uint8_t low4)
{
    if (useBitLss) {
        // MAME `wozfdc_device::read(offset)`:
        //   lss_sync();
        //   control(offset);
        //   if(!(offset & 1)) { lss_sync(1); return data_reg; }
        //   return 0xff;
        SubInstructionScope sub(cpuCycleTotal, motorClock_.peekBusTicks(
            cpu_ ? static_cast<uint64_t>(cpu_->getCurrentInstructionCycles()) : 0));
        lssSync(0);
        const bool wasQ6 = loadMode;
        handleSwitchAccess(low4);
        // IWM status read hook (MAME `iwm.cpp:107-109`, case 0x40):
        //   read $C0nE with Q6 high + Q7 low (this access clears Q7 but
        //   Q6 was already on) → return (status & 0x7F) | (wpt ? 0x80 : 0).
        //   status low 5 = mode low 5 (MAME `iwm.cpp:267`), bit 5 = the drive
        //   is enabled (`iwm.cpp:157-159`, cleared at :199 when it goes
        //   idle) — see iwmStatus(). The Apple //c+
        //   alt firmware probes this; without it the boot loop at $E51B
        //   (BEQ on `Y EOR status & $1F`) never falls through and the
        //   Monitor hangs before clearing the text page.
        if (iwmHost_ && low4 == 0xE && wasQ6) {
            // Even offset: MAME's extra sequencer cycle, as for $C0nC below.
            // Not observable today — the next access's lssSync(0) runs the
            // same cycle with the same inputs — but the hook must not be
            // the one place that skips it.
            lssSync(1);
            return iwmStatus();
        }
        // IWM write-handshake read hook (MAME `iwm.cpp:107-110`, case
        // 0x80): read $C0nC with Q7 high + Q6 low → return m_whd.
        //
        // `wozfdc_device::read` ends EVERY even offset with `lss_sync(1);
        // return data_reg` (wozfdc.cpp:206-212) — the extra sequencer cycle
        // the FDC gets between the CPU's address and its data phase. This
        // hook returned before it, so a write-mode $C0nC read left the LSS
        // one cycle behind where MAME puts it, on every machine. The sync
        // runs first now; only the returned BYTE is the IWM's.
        // POM2 doesn't run an IWM bit-shift timer in parallel with
        // the CPU, so we model whd at its idle resting value (0xBF):
        // bit 7 ("not-underrun" — 1 = ready) high, bit 6 ("write
        // request pending") low. The transient bit-6-set state that
        // a real IWM enters on entering MODE_WRITE only matters for
        // software with bit-cell-accurate timing requirements; the
        // //c+ alt firmware's `$C8A6: BIT $C0EC / BPL` ready loop and
        // its `$C960` companion both pass with bit-6-clear.
        if (iwmHost_ && low4 == 0xC && writeMode) {
            lssSync(1);
            return iwmWhd;
        }
        if (!(low4 & 1)) {
            lssSync(1);
            if (low4 == 0xC && (lssData & 0x80) && !writeMode && motorOn && images[activeDrive].isLoaded())
                lastReadCycle_[activeDrive] = cpuCycleTotal;
            // Debug log: capture (cycle, byte, qt) for hero_probe to dump.
            static const bool kLogReads = std::getenv("POM2_DEBUG_DISK_READS") != nullptr;
            if (kLogReads && low4 == 0xC) {
                if (readLog_.size() < kReadLogCap) {
                    readLog_.push_back({cpuCycleTotal, lssData,
                        static_cast<uint8_t>(headQuarterTrack[activeDrive])});
                } else {
                    readLog_[readLogCursor_++ % kReadLogCap] =
                        {cpuCycleTotal, lssData,
                         static_cast<uint8_t>(headQuarterTrack[activeDrive])};
                }
            }
            // Optional CSV stream log for post-mortem LSS analysis. Open
            // once on first hit when `POM2_DEBUG_DISK_STREAM=path` is set;
            // each $C0EC read appends `cycle,qt,data` so a Python pass can
            // reconstruct exactly what the controller delivered to the
            // CPU. Lifetime tied to process exit (FILE leaked
            // intentionally — flush-on-exit via stdio shutdown handler).
            static FILE* g_streamLog = []() -> FILE* {
                const std::string path = pom2::envUtf8("POM2_DEBUG_DISK_STREAM");
                if (path.empty()) return nullptr;
                FILE* f = pom2::fopenUtf8(path, "w");
                if (f) std::fprintf(f, "cycle,qt,data\n");
                return f;
            }();
            if (g_streamLog && low4 == 0xC) {
                std::fprintf(g_streamLog, "%llu,%d,%02x\n",
                    static_cast<unsigned long long>(cpuCycleTotal),
                    headQuarterTrack[activeDrive],
                    lssData);
            }
            return lssData;
        }
        // Odd reads drive nothing (MAME: $FF). [B] Sather, Understanding the
        // Apple II, Table 9.1 note 2 (p. 9-11, page image): "Access to even
        // addresses causes the data register contents to be transferred to
        // the data bus" ('323 enable on A0; AppleWin IORead); the IWM's A0 is its
        // /READ input (IWM spec rev 19, p. 5). No $C0nD WP shortcut.
        return openBus();
    }

    // Legacy gate path.
    const bool wasQ6Legacy = loadMode;
    handleSwitchAccess(low4);
    // IWM status read hook (same as the bit-LSS path above). Mirrored
    // here because POM2's test-rig and pre-disk-insert state both pin
    // `useBitLss = false` until a WOZ image or P6 PROM is in flight —
    // and the //c+ alt firmware probes $C0EE *before* the user clicks
    // a disk in the library.
    if (iwmHost_ && low4 == 0xE && wasQ6Legacy) return iwmStatus();
    if (iwmHost_ && low4 == 0xC && writeMode) {
        return iwmWhd;
    }
    DiskImage& img = images[activeDrive];
    if (low4 == 0xC && !writeMode && !loadMode) {
        if (!img.isLoaded() || !motorOn) return 0xFF;
        const uint8_t out = byteReady ? dataLatch : (dataLatch & 0x7F);
        if (out & 0x80) lastReadCycle_[activeDrive] = cpuCycleTotal;
        if (debugEnabled() && byteReady && !trace.sawFirstNibble) {
            trace.sawFirstNibble = true;
            char buf[96];
            std::snprintf(buf, sizeof(buf),
                "first GCR nibble served: $%02X (drive %d, track %d, pos %d)",
                dataLatch, activeDrive + 1,
                headQuarterTrack[activeDrive] / 4,
                trackPos[activeDrive]);
            pom2::log().info("Disk II", buf);
        }
        byteReady = false;
        return out;
    }
    // Same wire, same answer as the bit-LSS path: the medium's sense, and an
    // EMPTY drive reads write-ENABLED ("protected" until 2026-12-03, on an
    // unsourced picture of the sensor; CHANGELOG 2026-12-03, DiskIICard.h).
    // [A] (by report) tomcw, AppleWin issue #1433, 2025-10-03 — real Disk II
    //     card + drive A2M00003, motor on: protected $FF, disk removed $00.
    // [D] AppleWin ae28de0; MAME floppy.cpp:731-737 @ mame0289 agree.
    // [B] Apple drawing 050-0007-H, Disk II analog board (1978, bitsavers
    //     pdf/apple/disk/5_inch/050-0007-H_Disk_II_Analog.tif, page image,
    //     read 2026-12-10 by the source research) — W PROT (cable pin 20)
    //     and RD DATA (pin 16) leave through 74LS125 gates enabled by the
    //     cable's /ENBL: with the drive off the lines float, which fits the
    //     report's "the latch holds".
    // [F] Motor off is still not modelled: what the card reads from a
    //     floating line is the controller's input side (050-0005), not read.
    //     Other drives' photo switches (Sather p. 9-48) are not measured.
    if (low4 & 1) return openBus();   // odd: undriven, as above
    // $C0nE with Q6 still high is the SECOND half of the sense: DOS 3.3 does
    // `LDA $C08D,X / LDA $C08E,X / BMI`, so the flags it branches on come
    // from THIS read. MAME returns the data register on every even offset,
    // and in that state the sequencer has shifted WPT into bit 7. This gate
    // answered 0 — never protected — so with no roms/diskii_p6.rom a SAVE
    // onto a notched disk reported success while writeNibbleAt dropped every
    // byte (bug hunt 2026-09-16). Q7 is already low here: this very access
    // cleared it.
    if (low4 == 0xE && loadMode) {
        return senseWriteProtect() ? 0x80 : 0x00;
    }
    return 0;
}

void DiskIICard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    if (useBitLss) {
        // MAME `wozfdc_device::write(offset, data)`:
        //   lss_sync();
        //   control(offset);
        //   last_6502_write = data;
        SubInstructionScope sub(cpuCycleTotal, motorClock_.peekBusTicks(
            cpu_ ? static_cast<uint64_t>(cpu_->getCurrentInstructionCycles()) : 0));
        lssSync(0);
        const bool wasQ6 = loadMode;
        handleSwitchAccess(low4);
        // IWM mode_w hook (MAME `iwm.cpp:287-293` dispatch + `mode_w` 296-309,
        // tag `mame0289`): a write to an odd address with Q6=Q7=1 reaches
        // the mode register ONLY while the IWM is idle —
        // `if(m_active) data_w(data); else mode_w(data);`. With the motor
        // running the byte is write DATA, never a mode. `IWMDevice::write`
        // applies the rule (`IWMDevice.cpp:540-543`); this shadow did not
        // (audit `docs/audits/parite-iwm-2026-11-01.md`, constat 1), so the
        // first $FF sync byte of a 5.25" write on a //c landed in `iwmMode`,
        // arming mode bit 2 (`iwmTimerOff()`) and killing the 1.17 s motor
        // coast for the rest of the session — nothing ever clears iwmMode.
        // `spinning()` is this class's `m_active`: true through MODE_DELAY,
        // false once `stopSpindle()` has run. Real wozfdc has no mode
        // register at all, so the hook itself stays: without it the //c+
        // alt-firmware probe at $E512-$E522 (bank 1) spins forever.
        if (iwmHost_ && low4 == 0xF && wasQ6 && !spinning()) {
            iwmMode = v;
        }
        writeLatch = v;
        return;
    }

    // Legacy gate path. Mirror MAME wozfdc's `last_6502_write = data` —
    // latch every $C0Ex write regardless of low nibble, so a write to
    // any switch in the range (Q6 toggle, drive select, …) refreshes
    // the byte the next nibble flush will emit. The legacy advance
    // still consumes `writeLatch` only when `writeMode` is on, so
    // unconditional latching is harmless in read mode.
    const bool wasQ6LegacyW = loadMode;
    handleSwitchAccess(low4);
    // IWM mode_w shadow (matches the bit-LSS branch above, same idle
    // gate and same reason). Required for the //c+ alt-firmware probe
    // before any disk is mounted.
    if (iwmHost_ && low4 == 0xF && wasQ6LegacyW && !spinning()) {
        iwmMode = v;
    }
    writeLatch = v;
    if (writeMode && low4 == 0xD) {
        cycleAccum = 0;
    }
}

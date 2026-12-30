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

// DiskIICard — Apple Disk II Interface card (slot 6 by convention).
// Two-drive controller, 16-sector DOS 3.3 (.dsk / .do) and ProDOS-order
// (.po) images, plus raw .nib. Read-back via the bit-level LSS (Apple's P6
// when roms/diskii_p6.rom is loaded; POM2's own sequencer for a WOZ or a
// 13-sector disk without it) or the legacy 32-cycle gate (.dsk/.po/.nib
// with no P6).
//
// Soft-switch map (slot N at $C080+N*16; for slot 6 → $C0E0-$C0EF):
//
//   $C0n0/n1   Phase 0 off / on    head stepper coil 0
//   $C0n2/n3   Phase 1 off / on
//   $C0n4/n5   Phase 2 off / on
//   $C0n6/n7   Phase 3 off / on
//   $C0n8      Drive (motor) off
//   $C0n9      Drive (motor) on
//   $C0nA      Select drive 1   (activeDrive ← 0 → uses images[0])
//   $C0nB      Select drive 2   (activeDrive ← 1 → uses images[1])
//   $C0nC      Q6L  — shift / read data register
//   $C0nD      Q6H  — load / write-protect probe
//   $C0nE      Q7L  — read mode
//   $C0nF      Q7H  — write mode (the sequencer writes flux to the medium)
//
// Each drive owns its own DiskImage, head position (in quarter-tracks),
// and nibble-buffer cursor. Phase magnet energization is controller
// state and shared between the two drives — same as real hardware,
// where only the selected drive's head responds to phase pulses.
// Motor on/off is also a single controller signal; in real hardware it
// reaches the selected drive only, but POM2 models it as global since
// a stopped drive sees no LSS activity anyway (active==MODE_IDLE skips
// sync).
//
// Slot ROM ($Cs00-$CsFF, s=6 → $C600-$C6FF): POM2's own page, assembled for
// this slot (DiskIIBootRom.h; DiskIIBootRom13.h while a 13-sector disk is
// mounted), unless loadBootRom installs Apple's "P5A" 341-0027-A. Apple's
// 256-byte boot PROM. The PROM autodetects its slot via the standard
// JSR-$FF58 / TSX / LDA $0100,X trick, then steps the head to track 0,
// reads the first sector via the address-field/data-field state machine,
// and JMPs to the loaded boot1 at $0801.
//
// Head stepping: real Disk II hardware pulls the head magnet coils in a
// 4-phase rotational pattern. The head's mechanical position is at any
// quarter-track offset; each phase magnet has a "well" at a quarter-track
// position at twice the phase number, mod 8 (phase 0 at 0, 1 at 2, 2 at 4,
// 3 at 6: one phase is a half track). With one magnet
// energized the head settles at that magnet's well; with two adjacent
// magnets energized the head settles between them; opposing magnets
// (0+2 or 1+3) cancel and the head holds. State is held in
// *quarter-tracks* (0..159 = 40 tracks × 4, kQuarterTrackMax) so disks with quarter-track
// copy protection step accurately. The same algorithm is what MAME's
// `apple2_floppy_image_device` uses (see its phase-to-target lookup).
//
// Timing: at 1.0227 MHz with 4 µs bit cells, the LSS shift register
// outputs one nibble every ~32 CPU cycles. We accumulate cycles via
// advanceCycles() and step the track-buffer cursor accordingly. Reads of
// $C0nC return the latched nibble; between two nibbles bit 7 reads clear
// (byteReady), so a `BPL` loop waits for the next one.

#ifndef POM2_DISK_II_CARD_H
#define POM2_DISK_II_CARD_H

#include "DiskImage.h"
#include "HeadTrail.h"
#include "MediaWritePolicy.h"
#include "SlotBusClock.h"
#include "SlotPeripheral.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class M6502;
class FloppySoundSink;

namespace pom2 { class IWMDevice; }

class DiskIICard : public SlotPeripheral
{
public:
    double busClockFraction() const override { return motorClock_.fraction(); }
    void setBusClockFraction(double f) override { motorClock_.setFraction(f); }
    static constexpr int kDefaultSlot = 6;

    /// Construct with the slot number this card will be plugged into.
    /// The slot number is load-bearing: POM2's own boot PROMs
    /// (DiskIIBootRom.h, DiskIIBootRom13.h) are assembled for it — `$C0nC`
    /// absolute, X = slot×16 — and only Apple's P5A, when loadBootRom
    /// installs it, finds its slot at run time (`JSR $FF58 / TSX`).
    explicit DiskIICard(int slot = kDefaultSlot);
    /// Flushes both drives' pending write-back (see `flushPendingWrites`)
    /// so tearing the card down — process exit, profile switch — can't
    /// drop writes the user opted in to.
    ~DiskIICard();
    void rescueUnsavedMedia() override;

    int getSlot() const { return slot_; }

    /// Inject the host CPU pointer so the LSS can resolve the precise
    /// sub-instruction cycle of every $C0EX MMIO access. Without this,
    /// the LSS treats every MMIO access as happening at the START of the
    /// instruction, when in reality (per MAME's per-cycle state machine)
    /// the data fetch of `LDA $C0EC` happens on the 4th cycle (sub-cycle
    /// 3) and the LSS state at that exact moment is what software sees.
    /// Cycle-precise copy-protection schemes (Spiradisc, Locksmith, some
    /// Sirius / Sierra titles) rely on this. Stock DOS / ProDOS RWTS
    /// doesn't notice the difference. Safe to leave unset (nullptr) —
    /// behaviour falls back to instruction-aligned access timing.
    void setCpu(M6502* cpu) { cpu_ = cpu; }

    /// Inject the mechanical-sound source (head step, motor spin-up/down,
    /// disk insert/eject click). Optional — when nullptr the card is
    /// silent on the floppy-sound side (the data path is unchanged).
    /// Sound calls are sparse (mutex-guarded command queue inside the
    /// source) so this stays cheap even on read-heavy workloads.
    void setFloppySound(FloppySoundSink* fs) { sound_ = fs; }

    /// Force every drive's head back to track 0 and reset the LSS state.
    /// Used by the "Boot disk" UI shortcut so the boot PROM finds
    /// D5 AA 96 quickly even if a head wandered while waiting for a disk
    /// insert.
    void seekTrack0() {
        for (int d = 0; d < kDriveCount; ++d) {
            headQuarterTrack[d] = 0;
            trackPos[d]         = 0;
        }
        cycleAccum = 0;
        // The //c / //c+ on-board IWM caches (image, quarter-track); every
        // other head-moving path re-pushes it. Without this the IWM kept
        // reading the pre-boot quarter-track after the UI's "Boot disk"
        // shortcut yanked the head back to 0.
        pushIwmFloppy();
    }

    /// Load the 256-byte Disk II boot PROM from disk. Optional: until it
    /// succeeds the card serves POM2's own boot PROM (DiskIIBootRom.h, built
    /// in the constructor), which boots DOS 3.3 and ProDOS.
    bool loadBootRom(const std::string& path);
    bool hasBootRom() const { return bootRomLoaded; }
    /// True while the card boots with POM2's own PROM (DiskIIBootRom.h)
    /// rather than an Apple dump from loadBootRom().
    bool usingPom2BootRom() const;
    /// 13-sector boot PROM (Apple 341-0009, "P5" 13-sector) + LSS PROM
    /// (341-0010, "P6" 13-sector). The boot PROM is served instead of the
    /// 16-sector one only while a 13-sector (pre-DOS-3.3) disk is in DRIVE 1;
    /// without it, POM2's own 13-sector page (DiskIIBootRom13.h) is served.
    /// The 341-0010 is kept (and in the session identity) but not run: the
    /// 16-sector P6, or POM2's own sequencer, reads 5-and-3 nibbles
    /// (refreshMediaDerivedState, which also says how its dump is scrambled).
    bool loadBootRom13(const std::string& path);
    bool loadLssRom13(const std::string& path);

    /// Load the 256-byte Disk II Logic State Sequencer PROM (Apple part
    /// 341-0028-A, "P6"). When loaded, the card switches to a cycle-
    /// accurate bit-level LSS that drives Q6/Q7 and the data register
    /// per the PROM's state-table — a faithful port of MAME's
    /// `wozfdc.cpp lss_sync()`. Without this PROM, reads fall back to
    /// the simplified 32-cycle byteReady gate (which is good enough for
    /// stock DOS 3.3 / ProDOS RWTS but not for software like Copy II
    /// Plus that scans for sync-gap-shifted byte boundaries).
    /// `selectBitLss = false` only fills the table: WOZ media (which force
    /// the bit-level path) can be read, nibble media keep the legacy gate —
    /// what the card did with its embedded default before 2026-10-29.
    bool loadLssRom(const std::string& path, bool selectBitLss = true);
    bool hasLssRom() const { return p6RomLoaded; }
    struct SessionRestore {
        std::vector<uint8_t> runtime;
        std::array<std::unique_ptr<DiskImage>, 2> media;
        /// Each disk's own protection: the runtime record has one flag for
        /// the card, which loading it puts on both.
        std::array<bool, 2> writeBack{{true, true}};
        /// The pre-write record (appendPreWriteRecord), validated against
        /// the runtime and media above; empty when the state had none.
        std::vector<uint8_t> preWrite;
        int preWriteVersion = 2;   ///< of the section it came from (1: no write ends)
        std::vector<uint8_t> headStep;   ///< appendStepPacing, checked; empty: none
    };
    bool sessionReplacementReady() const override {
        for (int d = 0; d < kDriveCount; ++d)
            if (!ejecting_[d].expired() || owesWriteBack(d)) return false;
        return true;
    }
    bool installSessionIdentity(const std::vector<uint8_t>& bytes);
    void appendSessionIdentity(std::vector<uint8_t>& out) const;
    /// Whether a saved identity (appendSessionIdentity) names this card's
    /// firmware, for a restore that must not change it (the SDK's
    /// loadState): the same Apple dumps byte for byte. Where both the card's
    /// boot page and the saved one are POM2's own — this build's, or an
    /// earlier release's (DiskIICard_Session.cpp, kEarlierPom2BootPages) —
    /// either may replace the other.
    bool sessionIdentityAccepts(const std::vector<uint8_t>& saved) const;
    /// The session form: the runtime blob, then each drive's media record.
    /// `compactSurfaces` (every session since 2026-11-30): a drive whose
    /// runtime blob carries its writable nibble surface — the rewind's copy —
    /// marks it 2 and leaves the surface out, because the media record right
    /// after holds the same tracks; `prepareSessionState` puts it back from
    /// there. False writes both copies, the form released POM2s wrote and
    /// the SDK state keeps (Pom2Core_Snapshot.cpp).
    bool appendSessionState(std::vector<uint8_t>& out, std::string& error,
                            bool compactSurfaces = true) const;
    void appendSdkTiming(std::vector<uint8_t>& out) const;
    bool loadSdkTiming(const uint8_t* data, size_t size, bool apply);
    /// `preWrite`: this card's entry of the state's PREWRITE section, when it
    /// has one — checked against the restored drive and carried in `out`.
    /// `headStep`: its entry of the D2STEP section, likewise.
    bool prepareSessionState(const uint8_t* data, size_t len,
                             SessionRestore& out, std::string& error, bool allowWoz = false,
                             bool allowWritable = false,
                             const std::vector<uint8_t>* preWrite = nullptr,
                             int preWriteVersion = 2,
                             const std::vector<uint8_t>* headStep = nullptr) const;
    void applySessionState(SessionRestore&& prepared);
    /// `live`: the drive that holds the same copy now (DiskImage.h).
    static bool bindSdkBacking(SessionRestore& prepared, const std::string& backing, int drive = 0,
                               const DiskImage* live = nullptr);
    /// Is the bit-level LSS actually driving the head right now? Distinct
    /// from `hasLssRom()`: a mounted WOZ forces the bit-level path (through
    /// POM2's own sequencer when there is no `diskii_p6.rom`), and with
    /// neither the card runs the legacy 32-cycle gate. The
    /// Abstraction Levels panel reports exactly this difference — it is the
    /// L0-vs-fallback line for the whole 5.25" stack.
    bool usingBitLss() const { return useBitLss; }

    /// Number of drives the controller models. The Disk II Interface
    /// has two slots in the daisy chain (drive 1 = images[0], drive 2 =
    /// images[1]).
    static constexpr int kDriveCount = 2;

    /// True iff `drive` is a valid 0-based drive index. Used by the per-drive
    /// getters below to reject an out-of-range index instead of indexing the
    /// fixed-size images[]/headQuarterTrack[]/trackPos[] arrays out of bounds.
    static constexpr bool validDrive(int drive) {
        return drive >= 0 && drive < kDriveCount;
    }

    /// Insert / eject a disk image. The single-arg variants target
    /// drive 1 (= index 0) for backwards compatibility with existing UI
    /// and test call sites; pass an explicit drive index (0 or 1) for
    /// the two-arg form.
    ///
    /// insertDisk() reads and decodes the file INLINE, so a caller holding
    /// `stateMutex` holds it across the whole file read — 12.8 ms for a 32 MB
    /// image with a warm cache, most of a PAL frame, during which the CPU
    /// worker and the UI paint are both blocked. Callers on the UI thread
    /// should use the two-phase form below instead; this one stays for the
    /// single-threaded callers (CLI, headless, tests) where it reads better.
    bool insertDisk(int drive, const std::string& path);
    bool insertDisk(const std::string& path) { return insertDisk(0, path); }

    // Explicit live reload of a 16-sector image (raw or 2IMG). Snapshot under the
    // state lock, prepareDisk off-lock, then recheck before replacing tracks.
    struct ReloadRequest {
        std::string path;
        DiskImage::SectorOrder order{};
        bool forcedOrder = false;
        uint64_t mount = 0, writes = 0;
    };
    bool beginReload(int drive, ReloadRequest& request, std::string& error) const;
    bool finishReload(int drive, const ReloadRequest& request, DiskImage&& prepared,
                      std::string& error);

    /// Mount `path` and then ERASE the mounted surface: the drive holds a
    /// diskette that has never been formatted — no address fields anywhere
    /// — rather than the formatted-to-zeros disk a zero-filled image
    /// nibblizes into. See `DiskImage::eraseSurface` for what that means on
    /// the surface and why the container cannot express it on its own.
    ///
    /// The file is still what write-back lands in: once the guest formats
    /// the disk, `flushPendingWrites()` decodes the freshly written tracks
    /// into `path` as an ordinary image. The unformatted state is the
    /// MOUNTED medium's, and lasts until the guest writes.
    ///
    /// Returns false if the mount failed, or if the medium refuses the
    /// erase (physically write-protected, or a WOZ — say it with a TMAP
    /// of $FF instead).
    bool insertBlankDisk(int drive, const std::string& path);

    /// ── Two-phase mount ──────────────────────────────────────────────────
    /// Phase 1, to be called WITHOUT `stateMutex`: read and decode `path`
    /// into a detached image. This is the expensive half — all of the file
    /// I/O lives here and none of it touches card state, so nothing needs
    /// serialising against the CPU worker.
    ///
    /// Returns false with `error` filled in if the file cannot be used; the
    /// caller should report it and NOT proceed to phase 2.
    /// `forcedOrder` (STORAGE-006) bypasses the DOS/ProDOS sniff for a plain
    /// 143 360-byte sector image; null = auto-detect.
    static bool prepareDisk(const std::string& path, bool writeBackEnabled,
                            DiskImage& out, std::string& error,
                            const DiskImage::SectorOrder* forcedOrder = nullptr);

    /// Phase 2, to be called WITH `stateMutex` held: take over an image
    /// prepared by phase 1. Cheap — a move plus the LSS re-anchor — with one
    /// documented exception: if the OUTGOING medium has unsaved changes it is
    /// still flushed inline here, and a failed flush still refuses the swap.
    /// That is deliberate. Moving the flush out of the lock would mean either
    /// swapping before knowing whether the old medium could be written (which
    /// loses the user's changes when it cannot) or handing the dirty image
    /// back for the caller to commit (which loses them if the caller drops
    /// it). Latency is worth less than the only copy of somebody's disk. The
    /// case is rare in practice: the floppy autosave writes a dirty medium
    /// about a second after the drive goes quiet, so the outgoing disk is
    /// usually clean and the swap takes the fully unlocked path.
    ///
    /// A drive the controller is writing to takes the change all the same,
    /// as a person's hands would long after the sector ended: the write ends
    /// with the change, on the outgoing disk (`endWriteForMediaChange`), and
    /// the incoming one starts clean.
    bool installDisk(int drive, DiskImage&& prepared);

private:
    /// Commit a drive's pending write-back before its medium is dropped.
    /// False (with `mediaErrors[drive]` set) means the swap must be refused.
    /// A sector image the controller is writing to is saved with each track
    /// that write tore as it was when the write reached it, and keeps its
    /// live tracks afterwards (`usePreWriteTracks`, `keepLiveTracks`): the
    /// write may still go on.
    bool flushOutgoingForSwap(int drive);
    /// The state mutation shared by insertDisk() and installDisk(): adopt the
    /// image and re-anchor the LSS, track position and derived media state.
    bool installPreparedLocked(int drive, DiskImage&& replacement);

public:
    /// Eject `drive`, saving its write-back first. ONE-PHASE: the save runs
    /// inline, so a caller holding `stateMutex` freezes the machine and the
    /// window for the whole read-modify-write + rename. Composed from the
    /// three-step form below — kept for single-threaded callers (CLI, tests,
    /// `Pom2Core`) that have no lock to get out from under.
    bool ejectDisk(int drive);
    bool ejectDisk() { return ejectDisk(0); }

    /// ── Two-phase eject ──────────────────────────────────────────────────
    /// The mirror of `prepareDisk` + `installDisk`. Mount got its split in
    /// v0.8.5 (`MediaMount.h`); eject kept doing a full sector re-encode plus
    /// a write and two fsyncs with `stateMutex` held — the lock the CPU worker
    /// takes every 4096 cycles and the UI thread takes to paint every frame.
    ///
    /// Phase 1, WITH the lock: splice the in-flight write burst in, lift the
    /// whole medium out (a move — no syscall) and leave the bay empty. Returns
    /// null when there was nothing to write back; the bay is emptied either
    /// way. A `DiskImage` is ~242 KB, hence the heap.
    ///
    /// The drive stays RESERVED for as long as the returned payload lives:
    /// any install into it is refused until the caller has dropped the
    /// payload (committed) or handed it back (`restoreEjected`). Without the
    /// reservation, a disk mounted into the drive while phase 2 ran — the AI
    /// control server inserts from its own thread — made a failed commit's
    /// `restoreEjected` refuse, and the caller then destroyed the only copy of
    /// the guest's unsaved writes (bug hunt 2026-09-16).
    std::shared_ptr<DiskImage> takeEjectWriteBack(int drive);

    /// Phase 2, with NO lock held: write the lifted medium out. Static — by
    /// now the card may have been unplugged, and the payload is self-contained.
    static bool commitEjectWriteBack(DiskImage& pending, std::string& error);

    /// Phase-2 FAILURE undo, with the lock held: put the medium back so the
    /// user can fix the cause and retry, which is what the inline path always
    /// did. Refuses (returns false) if something was mounted into the bay
    /// while phase 2 ran unlocked — that disk wins, and the caller reports the
    /// loss rather than silently overwriting it.
    bool restoreEjected(int drive, std::shared_ptr<DiskImage> pending);

    /// Persist any pending write-back for both drives WITHOUT ejecting.
    /// insertDisk / ejectDisk already flush on the swap, but shutdown and
    /// profile switching tear the card down through neither — so a session's
    /// worth of guest writes used to die with the process even with
    /// write-back enabled. A no-op when write-back is off or the medium is
    /// physically write-protected.
    bool flushPendingWrites();
    /// The same for one drive: fold the in-flight burst in, then save
    /// `drive` if it is dirty. False (with `getLastError(drive)` set) on an
    /// invalid index or a failed save, which leaves the medium dirty. A
    /// sector being written is saved as `flushOutgoingForSwap` saves it.
    bool flushDrive(int drive);

    // All per-drive getters bound-check `drive` (0..kDriveCount-1) and return
    // a safe default out of range — insertDisk/ejectDisk already validate, so
    // these match that contract instead of indexing images[]/headQuarterTrack[]
    // out of bounds.
    bool isDiskLoaded(int drive = 0) const {
        return validDrive(drive) && images[drive].isLoaded();
    }
    const std::string& getDiskPath (int drive = 0) const {
        static const std::string kEmpty;
        return validDrive(drive) ? images[drive].getPath() : kEmpty;
    }
    const std::string& getLastError(int drive = 0) const {
        static const std::string kEmpty;
        if (!validDrive(drive)) return kEmpty;
        return mediaErrors[drive].empty() ? images[drive].getLastError()
                                          : mediaErrors[drive];
    }

    int  getCurrentTrack(int drive = 0) const { return validDrive(drive) ? headQuarterTrack[drive] / 4 : 0; }
    int  getHalfTrack   (int drive = 0) const { return validDrive(drive) ? headQuarterTrack[drive] / 2 : 0; }
    int  getQuarterTrack(int drive = 0) const { return validDrive(drive) ? headQuarterTrack[drive] : 0; }
    bool isMotorOn() const { return motorOn; }
    /// The sequencer's data register (the 74LS323), as an even read shows it.
    uint8_t dataRegister() const { return lssData; }
    /// The sequencer as MOTOR ON low leaves it (clearSequencerFlipFlops):
    /// state 0, no pulse, WR DATA low, POM2's own sequencer's counters at 0.
    bool sequencerCleared() const {
        return (address & 0xF1) == 0x10 && !writeLineActive && seqCount_ == 0
            && !seqSeen_ && !seqPending_ && !seqWriteBit_;
    }
    /// Rotating media supplied a data-latch byte within the given bus cycles.
    bool readRecently(uint64_t maxBusCycles) const;
    /// Index of the drive currently selected by the most recent
    /// $C0nA / $C0nB access (0 = drive 1, 1 = drive 2).
    int  getActiveDrive() const { return activeDrive; }
    int  getTrackPosition(int drive = 0) const { return validDrive(drive) ? trackPos[drive] : 0; }
    /// Cursor in the LSS-cycle coordinates of fluxEvents(); caller holds state lock.
    int getFluxPosition(int drive = 0) const {
        if (!validDrive(drive) || revolutionStartLssCycle[drive] == kNeverRev) return 0;
        const int period = images[drive].trackPeriod(headQuarterTrack[drive]);
        return period > 0 ? int((lssCycle - uint64_t(revolutionStartLssCycle[drive])) % uint64_t(period)) : 0;
    }
    /// Angular position for surface inspection (one turn, clockwise from index).
    /// The nibble sequencer has only a byte cursor; its angle is approximate.
    float headTurn(int drive) const {
        if (!isDiskLoaded(drive)) return -1.f;
        if (!useBitLss) return float(trackPos[drive]) / float(images[drive].trackNibbles(
            DiskImage::wholeTrackOf(headQuarterTrack[drive])));
        const int period = images[drive].trackPeriod(headQuarterTrack[drive]);
        if (period <= 0) return -1.f;
        const int position = revolutionStartLssCycle[drive] == kNeverRev
            ? int(stoppedPosition[drive] % period) : getFluxPosition(drive);
        return float(position) / period;
    }
    /// Where each head has been, per quarter-track, on the card's own stock
    /// bus clock (HeadTrail.h) — the Disk Inspector's trail. Host-side only.
    pom2::HeadTrail& headTrail(int drive) { return headTrail_[validDrive(drive) ? drive : 0]; }
    bool hasUnsavedChanges(int drive = 0) const { return validDrive(drive) && images[drive].hasUnsavedChanges(); }
    /// Both drives, for the background autosave (MediaAutosave.h). A burst
    /// the controller has not folded into the image yet is simply picked up
    /// by the next capture: nothing is retired that was not captured. But no
    /// capture is taken while the controller is WRITING to the drive: the
    /// sequencer folds a burst into the image every 30 transitions, so the
    /// surface then holds part of a sector — a sector image refused the save
    /// ("no longer decodes") and left a stray `.recovered.woz`, a WOZ or a
    /// .nib saved the torn sector. A FORCED capture (POST /disk/sync, the
    /// save before a mount into the other drive) took it all the same, since
    /// the quiet period that keeps the timed one off a running write does
    /// not apply to it (bug hunt 2026-12-01). See DriveAutosave.
    pom2::MediumPersistence persistence(int drive = 0) const
    { return validDrive(drive) ? images[drive].persistence() : pom2::MediumPersistence{}; }
    std::vector<pom2::AutosavedMedium*> autosavedMedia() override
    {
        std::vector<pom2::AutosavedMedium*> result;
        for (auto& d : driveAutosave_) result.push_back(&d);
        return result;
    }
    /// True while the controller is writing to `drive`: it is the selected
    /// drive, it turns, and Q7 is high (write mode). Its image then holds
    /// a part-written sector until the guest drops Q7.
    bool writeSessionOpen(int drive) const;
    /// The machine this card belongs to is being replaced (a session load
    /// that rebuilds it): a write in progress ends here, as at a change of
    /// disk, so the card's teardown folds no part of it into a disk the load
    /// found saved — and writes no file under the state lock. A disk saved
    /// for the load (writeSavedForLoad) leaves its file alone from here on.
    void endWritesForReplacement();

    /// ── A session load over a drive being written (SessionMachine.cpp) ──
    /// The load ends the write, as a change of disk does; the disk then
    /// keeps every sector the program finished and the one it is in the
    /// middle of as it was before the write. Its unsaved changes are saved
    /// BEFORE the load, through the two-phase path:
    /// Phase 1, with the lock: capture what the disk keeps (a sector image's
    /// torn tracks as the write found them, `usePreWriteTracks`; the live
    /// tracks stay with the write). `out.valid` false: nothing to save on
    /// this drive (not being written, nothing unsaved, an autosave in
    /// flight). False, `error` set: the capture was refused.
    struct LoadSaveStamp { uint64_t flushes = 0, events = 0; };
    bool captureWriteForLoad(int drive, DiskImage::PendingWriteBack& out,
                             LoadSaveStamp& stamp, std::string& error);
    /// Phase 3, with the lock, once `DiskImage::commitWriteBack` put the
    /// capture in the file: if the controller has written nothing since,
    /// the disk owes nothing the load would lose.
    void noteWriteSavedForLoad(int drive, const LoadSaveStamp& stamp);
    /// True while that save still holds: the same write, nothing written
    /// since, no autosave in flight. The load's checks then let the drive go.
    bool writeSavedForLoad(int drive) const;
    /// What a load would lose on `drive`: pending write-back the file does
    /// not hold, short of a write saved for the load.
    bool owesWriteBack(int drive) const {
        return validDrive(drive) && images[drive].hasPendingWriteBack() && !writeSavedForLoad(drive);
    }
    /// The PREWRITE record of this card (session and SDK states; DiskIICard_
    /// Cycles.cpp): the drive being written to and, for each track the write
    /// reached, the stretch of its copy that differs from the track as it
    /// is. Nothing when no write is open on a sector image.
    void appendPreWriteRecord(std::vector<uint8_t>& out, int version = 2) const;
    /// The shortest arc of a turn holding every nibble where `copy` and the
    /// track differ, ties to the first (0, 0 when equal). DiskIICard_Cycles.cpp.
    static void differingArc(const DiskImage& img, int track, const DiskImage::TrackBuffer& copy,
                             int& start, int& length);

private:
    /// One drive as the autosave poll sees it: the image's own poll, except
    /// that while `writeSessionOpen` the capture waits for the write to end.
    /// A forced poll then reports a commit that failed, saying why — the
    /// sync must not read as done while the guest's sector is still in the
    /// controller — and the medium stays dirty for the timed autosave.
    class DriveAutosave final : public pom2::AutosavedMedium {
    public:
        DriveAutosave(DiskIICard& card, int drive) : card_(card), drive_(drive) {}
        std::shared_ptr<pom2::MediaCommitOperation>
        pollAutosave(pom2::MediaCommitExecutor& executor, bool force) override;
        pom2::MediumPersistence persistence() const override;
    private:
        DiskIICard& card_;
        int         drive_;
    };
    DriveAutosave driveAutosave_[kDriveCount]{{*this, 0}, {*this, 1}};

public:
    /// PHYSICAL write-protect of the medium (WOZ INFO+2 / 2IMG WP flag) —
    /// distinct from the write-back opt-in. The UI needs both to tell the
    /// user *why* the guest is seeing a write-protected disk.
    /// The notch on the disk in `drive` (MediaNotch.h): the file's read-only
    /// bit, re-applied here after the user flipped it. Per DRIVE — it is the
    /// disk's property, unlike the card-wide write-back flag below.
    void setDriveHostWriteProtected(int drive, bool on) {
        if (validDrive(drive)) images[drive].setHostWriteProtected(on);
    }
    bool isFileWriteProtected(int drive = 0) const {
        return validDrive(drive) && images[drive].isFileWriteProtected();
    }
    /// Total nibble write flushes (across both drives) since last reset.
    /// Used by the dos33_save smoke test to confirm SAVE actually
    /// exercised the write pipeline (vs. erroring out before any write).
    uint64_t getWriteFlushCount() const { return writeFlushCount; }

    /// Bind the //c / //c+ on-board IWM. When set, DiskIICard pushes
    /// `setFloppy(image, qt)` updates to the IWM on every disk insert /
    /// eject / drive-select / seek, so the standalone IWMDevice state
    /// machine (MAME `iwm.cpp` port, see `IWMDevice.{h,cpp}`) can walk
    /// the same flux stream as DiskIICard. Non-owning pointer set by
    /// EmulationController.
    void setIWM(pom2::IWMDevice* iwm) {
        iwm_ = iwm;
        pushIwmFloppy();
    }

    /// Machine-class flag for the IWM-only $C0nE/$C0nF register hooks (mode
    /// register + write handshake). A real wozfdc has neither, so on a II/II+/
    /// //e a `STA $C08F,X` must not latch guest data and a `$C0nE` read must
    /// fall through to the plain Disk II path. Defaults to ON (the //c and //c+
    /// boot through these hooks and the standalone tests build the card by
    /// hand); `SlotCardFactory` and `Core::attachDiskII` turn it off for
    /// every profile with physical slots. Bug hunt #3 M10.
    void setIwmHost(bool on) { iwmHost_ = on; }
    bool iwmHost() const { return iwmHost_; }

    /// The process write policy (MediaWritePolicy.h): when true, the guest's
    /// writes reach the source file (autosave, eject, explicit save). Default
    /// ON — pom2::mediaWritableByDefault(); POM2_MEDIA_WRITE_DEFAULT=protected
    /// turns it off. Card-wide, applies to both drives; a disk's own
    /// protection is the notch (setDriveHostWriteProtected).
    void setWriteBackEnabled(bool on) {
        for (int d = 0; d < kDriveCount; ++d) images[d].setWriteBackEnabled(on);
        writeBackEnabled = on;
    }
    bool isWriteBackEnabled() const { return writeBackEnabled; }

    /// The mounted image in `drive`. Same escape hatch as
    /// `SmartPort35Unit::image()` — the Disk II panel and the media
    /// contract talk to the leaf through the card.
    DiskImage& driveImage(int drive) {
        return images[validDrive(drive) ? drive : 0];
    }
    const DiskImage& driveImage(int drive) const {
        return images[validDrive(drive) ? drive : 0];
    }

    // ─── SlotPeripheral overrides ────────────────────────────────────────
    std::string_view name() const override { return "Disk II"; }
    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    uint8_t slotRomRead(uint8_t low8) override;
    // Side-effect-free view for the debugger (bug hunt 2026-11-18: without
    // it the stepper read $00 here and F8 over a call into this ROM ran away).
    bool peekSlotRom(uint8_t low8, uint8_t& out) const override
    {
        out = (serving13_ ? bootRom13 : bootRom)[low8];
        return true;
    }

    void    advanceCycles(int cycles) override;
    /// The motor-off delay is the controller's 556 timer, real time: under
    /// a Zip or TransWarp it ran out ~4x early in accelerated CPU cycles.
    /// `motorOffDelay` counts STOCK bus cycles, converted here.
    void    setCpuClock(double hz) override { motorClock_.setCpuClock(hz); syncFluxClock(); }
    /// The machine's clock wins over the paced one (SlotPeripheral.h,
    /// STORAGE-015): the platter, the sequencer and the 556 keep the
    /// machine's time whatever the speed menu says.
    void    setMachineCpuClock(double hz) override { motorClock_.setCpuClock(hz); syncFluxClock(); }
    void    setStandardClock(double hz) override { motorClock_.setBusClock(hz); syncFluxClock(); }
    /// The sequencer steps twice per STOCK bus cycle, so the bus clock is
    /// what places a WOZ FLUX track's 125 ns ticks on the LSS timeline
    /// (DiskImage::setFluxClockHz). Told to both media whenever the clock
    /// or a medium changes.
    void    syncFluxClock()
    {
        for (DiskImage& img : images) img.setFluxClockHz(motorClock_.busHz());
    }
    void    onReset() override;
    /// Power-on also clears the IWM mode shadow: IWMDevice::reset() zeroes
    /// its own on a cold boot, and this copy of the same register kept its
    /// bits (bit 2 = no 1 s motor coast) into the next machine.
    /// [B] IWM Specification rev 19 (Apple, 1982-09-24) p. 8 (OCR): "All
    /// eight mode bits are reset to 0 by /RESET low"; also Apple IIc
    /// Technical Reference 2nd ed. (1987) Table 11-14 p. 326, IWM pin 23.
    /// [D] MAME iwm.cpp device_reset @ mame0289 (m_mode = 0) agrees.
    void    onPowerCycle() override { iwmMode = 0; onReset(); }
    /// A hard reset zeroes the IWM's mode register (IWMDevice::reset, from
    /// EmulationController::hardReset) and used to leave this copy of it:
    /// bit 2 set by the previous program kept the 5.25" motor from coasting
    /// under the next one. Ctrl-Reset reaches the IWM on a plain //c.
    /// On the //c+ the MIG issues the reset separately.
    /// [B] IWM Specification rev 19 p. 8 (OCR) — mode bits 0 after /RESET.
    /// [D] MAME iwm.cpp device_reset @ mame0289 (m_mode = 0) agrees.
    void    onIwmReset() override { iwmMode = 0; }

    // Rewind/snapshot: serialize the mechanical + LSS runtime state (head
    // position, motor, phase magnets, data register, sequencer, timing) so a
    // rewind doesn't leave an in-progress read on the wrong nibble. The
    // boot/P6 PROMs are NOT captured; the writable nibble tracks of a loaded,
    // unprotected, non-WOZ disk ARE (D2S1 v2+, with the image's identity hash
    // since v3), so a rewind undoes nibble writes. See DiskIICard.cpp.
    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    /// D2S1 v6 tail, after everything else: per drive a flag and, for a
    /// drive whose nibbles are captured, its write framing
    /// (DiskImage::appendWriteFraming). Fits = the sizes add up.
    void appendFramingTail(std::vector<uint8_t>& out) const;
    static bool framingTailFits(const uint8_t* data, std::size_t len);
    /// `data` null (an older blob): drives whose media was restored start a
    /// fresh burst rather than keep the abandoned future's framing.
    void loadFramingTail(const uint8_t* data, std::size_t len,
                         const bool mediaApplied[]);
    /// Size of the D2S1 FIXED header (magic + version + the scalar body),
    /// before the optional per-drive nibble captures. `appendSessionState`
    /// used to carry it as a literal `83`, which silently pointed into the
    /// middle of the body the day a field was added — that is how adding
    /// it, never retype it.
    static constexpr std::size_t kSnapFixedBytes =
        5 +                     // magic(4) + version(1)
        4 + 1 +                 // activeDrive + active
        1 + 4 +                 // motorOn + motorOffDelay
        1 + 1 +                 // writeMode + loadMode
        1 + 1 +                 // iwmMode + iwmWhd
        1 + 1 +                 // writeBackEnabled + writeLatch
        4 +                     // phaseOn[4]
        kDriveCount * 4 +       // headQuarterTrack
        kDriveCount * 4 +       // trackPos
        4 +                     // cycleAccum
        1 + 1 +                 // dataLatch + byteReady
        1 + 1 +                 // serving13_ + useBitLss
        1 + 1 +                 // address + lssData
        8 + 8 +                 // lssCycle + cpuCycleTotal
        kDriveCount * 8 +       // revolutionStartLssCycle
        kDriveCount * 8;        // stoppedPosition
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// Beside the blob in a rewind frame, when there is any: the last head
    /// step, still cancellable for kStepperResponseCycles, and the phase
    /// lines each drive last received, where the latch alone does not give
    /// them back. Without them a replay kept a step the run had cancelled,
    /// the head a half track off (bug hunt 2026-12-23). A session carries
    /// this part alone (appendStepPacing) in its D2STEP section.
    /// Then, only while a sector image is being written, the copy its
    /// unfinished sector would be restored from (appendPreWriteRecord): a few
    /// hundred bytes for a sector.
    void appendStepPacing(std::vector<uint8_t>& out) const;
    void appendReplayPacing(std::vector<uint8_t>& out) const override;
    void loadReplayPacing(const uint8_t* data, std::size_t len) override;
    /// A replay's check, with the pacing above: where the two heads stand.
    /// Not the whole blob, which a card with a pacing and no witness is
    /// compared by (witnessProcessors): it carries the nibble tracks.
    void appendReplayWitness(std::vector<uint8_t>& out) const override
    {
        for (const int head : headQuarterTrack) out.push_back(static_cast<uint8_t>(head));
    }

private:
    /// The phase lines per drive as a blob alone gives them: the latch on
    /// the selected drive when the controller is enabled, the other idle.
    std::array<uint8_t, 2> drivePhasesFromLatch() const;
    void refreshEnabledDrivePhases();
    int slot_;
    /// Optional CPU pointer for sub-instruction cycle resolution at MMIO
    /// access points. See `setCpu()` doc above.
    M6502* cpu_ = nullptr;
    FloppySoundSink* sound_ = nullptr;
    std::array<DiskImage, kDriveCount> images{};
    /// The outgoing medium of a two-phase eject, while its commit is pending
    /// (see takeEjectWriteBack). Expired = the drive is free.
    std::array<std::weak_ptr<DiskImage>, kDriveCount> ejecting_{};
    std::array<std::string, kDriveCount> mediaErrors{};
    /// Drive currently routed to the LSS / legacy gate. Set by control()
    /// in response to $C0nA ($activeDrive=0) or $C0nB ($activeDrive=1).
    /// RESET selects drive 1: [B] Sather, Understanding the Apple II, Table
    /// 9.1 note 1 (p. 9-11), "RESET' forces all switches off" (onReset has
    /// the rest).
    int activeDrive = 0;
    std::array<uint8_t, 256> bootRom{};
    bool bootRomLoaded = false;
    // 13-sector boot PROM — served only when serving13_: POM2's own
    // (DiskIIBootRom13.h) until loadBootRom13() installs Apple's 341-0009.
    std::array<uint8_t, 256> bootRom13{};
    bool bootRom13Loaded = false;

    // Atomic: read by the UI thread (updateAutoTurbo's disk-activity poll)
    // while the worker writes it from soft-switch handling — same reason
    // Block512Backing::isBusy is atomic. Relaxed-equivalent plain ops are
    // fine (a one-frame-late turbo decision is harmless; the flag carries
    // no dependent data).
    std::atomic<bool> motorOn { false };
    // MAME `wozfdc_device::active` — MODE_IDLE / MODE_ACTIVE / MODE_DELAY.
    // MODE_DELAY: a motor-off ($C0E8) command does NOT stop the drive
    // immediately; `delay_timer` holds the LSS active for ~1 second of
    // CPU cycles before the head transitions to MODE_IDLE. A fresh
    // motor-on ($C0E9) during the delay cancels it (back to MODE_ACTIVE).
    enum ActiveMode { MODE_IDLE = 0, MODE_ACTIVE, MODE_DELAY };
    ActiveMode active = MODE_IDLE;
    int  motorOffDelay = 0;     // STOCK bus cycles (see setCpuClock)
    /// The 556's motor-control half (D2): [B] Apple drawing 050-0005-01 and
    /// Sather, Understanding the Apple II, Fig. 9.8 p. 9-12 (page image) —
    /// C2 = 22 uF charges through R5 = 47 kOhm from 0 to the 2/3 Vcc
    /// threshold, T = R5 * C2 * ln 3 = 1.136 s. MAME's wozfdc uses a round
    /// 1 s. Nominal parts; a real card's electrolytic is +/-20 %.
    /// [B] Sather, Understanding the Apple II (1983), p. 9-13 (archive.org
    ///     OCR text): the NE556 delays "drive turn-off until one second after
    ///     a reference to $C088,X" — the nominal, not the parts.
    /// [F] The start: the same 050-0005-01 has an open-collector 74LS05 (B2)
    ///     charge the 22 uF before the 556 triggers, some ms by calculation,
    ///     so a few cycles between $C0n9 and $C0n8 might not start the drive.
    ///     POM2 starts at once. Settled by: a scope on ENABLE after $C0n9.
    /// On an IWM host the rev B enable timer replaces the 556. See
    /// IWMDriveTimer.h for the measured counts and mode selection.
    static constexpr double kMotorOffSeconds = 47e3 * 22e-6 * 1.0986122886681098;
    int motorOffCycles() const;
public:
    /// The IWM shadow's mode register, for tests that need to prove a guest
    /// never reached it. A real 5.25" write sends its first sync byte to
    /// $C0nF with Q6 already high, so the idle gate on that write is the
    /// only thing keeping this at 0 across an RWTS write
    /// (`dos33_save_smoke`, `docs/audits/parite-iwm-2026-11-01.md`).
    uint8_t iwmModeRegister() const { return iwmMode; }
private:
    /// The spindle stops now: the end of the 556 / IWM countdown, or an
    /// immediate stop (DiskIICard_Cycles.cpp).
    void stopSpindle();
    void rememberStoppedPosition(int drive);   // mon_w(true)'s angle (Cycles.cpp)
    pom2::SlotBusClock motorClock_;   // CPU cycles -> stock: LSS, delay, stepper
    bool writeMode = false;     // Q7 latch: false=read, true=write
    bool loadMode  = false;     // Q6 latch: false=shift, true=load

    // IWM (Apple Integrated Wozniak Machine) register shadows. The
    // Apple //c / //c+ internal firmware drives slot 6 as an IWM, not
    // as a Disk II / wozfdc. The four "real" registers MAME tracks
    // ([D] iwm.cpp:49-52 @ mame0289) plus the data path are unified into the LSS
    // state above; the bits that diverge from a plain Disk II are:
    //
    //   * mode   — written by `STA $C0EF` when Q6 is already high
    //              and the motor is off. [B] IWM spec rev 19 pp. 7, 9 (page
    //              images) gives the decode and the D0-D4 echo in status.
    //              [D] MAME `iwm.cpp:296-309 mode_w` @ mame0289 agrees.
    //   * whd    — write-handshake register. Returned by reads of
    //              $C0EC when Q7 is high + Q6 is low (control = 0x80;
    //              MAME `iwm.cpp:130 @ mame0289`). [B] IWM spec rev 19 pp. 7, 9
    //              (page images): bits 0-5 read as ones, bit 6 = write state,
    //              cleared by an underrun, bit 7 = buffer ready. Bit 7 = "ready" (1 = idle/OK),
    //              bit 6 = "in write mode" (set on Q7 rising edge,
    //              cleared on idle — `iwm.cpp:216 / 232 / 95 @ mame0289`). Cold
    //              value 0xBF (`iwm.cpp:69 @ mame0289`); we mirror that so the
    //              //c+ alt firmware's `BIT $C0EC / BPL` ready loop
    //              at `$C8A6-$C8A9` falls through on the first read.
    //
    // Existing Disk II smoke tests don't read $C0EC under Q7=1 (write
    // mode reads are atypical for the standard Disk II boot), so
    // returning whd there is a no-op for them.
    uint8_t iwmMode = 0;
    bool    iwmHost_ = true;   // see setIwmHost()
    // Read as | $3F. In an asynchronous burst bits 3-0 count the bits left.
    uint8_t iwmWhd  = 0xBF;
    // Writable by default (2026-09-08): a peripheral writes unless the user
    // protects it, and the protection is visible and editable in every media
    // panel. Forwarded to DiskImage on toggle.
    bool writeBackEnabled = pom2::mediaWritableByDefault();
    uint8_t writeLatch = 0xFF;         // latched data nibble for next bit-cell flush

    // Head stepper. phaseOn[i] = magnet i currently energized. The phase
    // signals are controller state and shared between the two drives —
    // only the selected drive's head physically moves in response.
    std::array<bool, 4> phaseOn{};
    // The phase lines each DRIVE acts on: the latch while that drive is
    // enabled, what it last saw once it is not (MAME's per-floppy `m_phases`).
    // The write-protect line reads THIS (senseWriteProtect).
    std::array<uint8_t, 2> drivePhases_{};
    /// The drive just enabled or selected acts on the phase latch as it
    /// stands, on a Disk II card and on an IWM alike.
    /// [B] Apple 050-0005-01 p. 2 (page image): C2's Q0-Q3 (pins 4-7) go
    ///     straight to cable pins 2, 4, 6, 8, gated by neither MOTOR ON nor the
    ///     drive select. Apple 050-0007-H, Disk II analog board (page image):
    ///     they drive the ULN2003 ungated; /ENBL switches the coils' +12 V. So
    ///     a phase already on pulls the head when the enable comes, as a phase
    ///     raised then would (seekPhaseW): to its well, not at all if the head
    ///     is there or two phases away.
    /// [A] (by report) AppleWin issue #926, logic analyser: the phases change
    ///     with the drives off.
    /// [D] MAME agrees for the IWM (iwm.cpp:114, applefdintf.cpp:96-100 @
    ///     mame0289); its wozfdc forwards a phase only on the phase's access.
    void driveSeesPhases();
    // Head position in quarter-tracks, per drive: from 0 (track 0) to
    // kQuarterTrackMax = 159 (track 39.75, DiskIICard.cpp), past a .dsk's 35
    // tracks as on the drive. Quarter-tracks are needed for some copy protections;
    // the standard DOS 3.3 / ProDOS skew uses whole tracks (qt mod 4 == 0).
    int headQuarterTrack[kDriveCount] = {0, 0};

    // Position into the active drive's track nibble buffer (0..6655).
    // Wraps continuously while the motor is on. Used by the legacy
    // 32-cycle gate and the LSS write path (where a complete write
    // nibble lands at trackPos[activeDrive]).
    int trackPos[kDriveCount] = {0, 0};
    int cycleAccum = 0;       // CPU cycles since the last nibble advance

    // LSS shift-register model (legacy 32-cycle gate). While a new
    // nibble is assembling, the data register's bit 7 reads as 0
    // (intermediate shift state), so the host CPU's `LDA $C0EC ; BPL
    // loop` busy-wait holds until the full byte is in.
    uint8_t dataLatch = 0;
    bool    byteReady = false;

    // ── Bit-level LSS state (when useBitLss == true) ─────────────────
    //
    // Port of the Apple Disk II Logic State Sequencer, faithful to MAME's
    // `wozfdc.cpp:358-437 lss_sync()` @ mame0289 [D]. The 256-byte P6 PROM (341-0028-A)
    // is indexed by a persistent 8-bit address register whose bits are:
    //
    //   bit 7  state[3]  (= prev opcode bit 7)
    //   bit 6  state[2]  (= prev opcode bit 6)
    //   bit 5  state[0]  (= prev opcode bit 4)  ← scrambled with state[1]
    //   bit 4  !PULSE    (no flux transition this sub-cell)
    //   bit 3  Q7        (mode_write — 0=read, 1=write)
    //   bit 2  Q6        (mode_load — 0=shift, 1=load)
    //   bit 1  QA        (data register MSB, sampled AFTER each opcode)
    //   bit 0  state[1]  (= prev opcode bit 5)  ← scrambled with state[0]
    //
    // The PROM byte read at that address is the opcode for the current
    // LSS tick. Its high nibble becomes the *new* state (re-scrambled into
    // address bits 7,6,5,0 via MAME's exact pack: `(opcode & 0xC0) |
    // ((opcode & 0x20) >> 5) | ((opcode & 0x10) << 1)`). Its low nibble is
    // the ALU op on the data register, dispatched per MAME's full range:
    //
    //     0x0..0x7      CLR  data ← 0
    //     0x8, 0xC      NOP
    //     0x9           SL0  data ← (data << 1)
    //     0xA, 0xE      SR   data ← (data >> 1) | (write-protect ? 0x80 : 0)
    //     0xB, 0xF      LD   data ← writeLatch (CPU bus)
    //     0xD           SL1  data ← (data << 1) | 1
    //
    // In write mode, bit 7 of the new address (= opcode bit 7 = new
    // state[3]) is the WRITE_DATA bit driven onto the disk surface for
    // the next cell.
    //
    // roms/diskii_p6.rom is in MAME's address layout (the apple2js
    // `SEQUENCER_ROM_16` table holds the same 256 logical bytes, indexed
    // differently). Empty until loadLssRom().
    std::array<uint8_t, 256> p6Rom{};
    bool    p6RomLoaded = false;
    bool    lssTable_   = false;        // p6Rom holds a table (any way in)
    // POM2's own read sequencer (ownSequencerStep), which runs when there is
    // no P6 table: LSS cycles to the next bit decision, a pulse seen in this
    // bit cell, and a 1 that arrived while a finished byte was being held.
    int     seqCount_   = 0;
    bool    seqSeen_    = false;
    bool    seqPending_ = false;
    bool    seqWriteBit_ = false;           // bit decided, emitted next cell
    bool    seqLoaded_  = false;            // the CPU wrote since Q6 rose: the register loads
    void    ownSequencerStep(DiskImage& img, int qt, int64_t revStart);
    /// The IWM writing in its asynchronous mode (DiskIICard_Sequencer.cpp).
    void    iwmAsyncWriteStep(DiskImage& img, int qt, int64_t revStart);
    bool    iwmAsyncWriteMode() const { return iwmHost_ && (iwmMode & 0x02) != 0; }
    bool    iwmAsyncWrite() const { return writeMode && iwmAsyncWriteMode(); }
    /// $C0nC in write mode. With nothing turning (this card is also the shadow of the
    /// //c's 3.5" and SmartPort traffic) no byte is ever taken: always "ready", and never
    /// "in a write". [C] The ROMs wait for both ($C8A6 on the //c Plus, $C9B2 on the //c).
    uint8_t iwmHandshake() const {
        const bool turns = images[activeDrive].isLoaded() && motorOn && (useBitLss || motorOffDelay <= 0);
        return turns ? static_cast<uint8_t>(iwmWhd | 0x3F) : uint8_t{0xBF};
    }
    /// The write current is on: Q7, less an asynchronous write that ran out of bytes.
    bool    writeCurrentOn() const { return writeMode && (!iwmAsyncWriteMode() || (iwmWhd & 0x40) != 0); }
    void    recordWriteLine(DiskImage& img, int qt, int64_t revStart, bool level);
    // 13-sector (341-0010) LSS PROM + the "this card is currently a
    // 13-sector controller" latch. serving13_ is recomputed on every insert
    // and eject (refreshMediaDerivedState) from whether DRIVE 1 holds a
    // 13-sector disk and a 13-sector boot page is loaded (POM2's own by
    // default); slotRomRead then serves the 13-sector boot page. p6Rom13 is
    // not indexed: lssSync keeps the 16-sector table. The bytes are as dumped,
    // in the P5 socket's pin order (refreshMediaDerivedState).
    std::array<uint8_t, 256> p6Rom13{};
    bool    p6Rom13Loaded = false;
    bool    serving13_    = false;
    bool    useBitLss   = false;        // false → legacy 32-cycle gate
    uint8_t address     = 0x10;         // MAME's persistent LSS address reg
    uint8_t lssData     = 0;            // 8-bit shift / data register

    // ── MAME wozfdc cycle bookkeeping ───────────────────────────────────
    //
    // MAME's `wozfdc_device::cycles` is the absolute LSS-cycle counter
    // (clock = 2× CPU clock; one PROM lookup per LSS cycle). The CPU side
    // calls `lss_sync()` whose loop runs from `cycles` up to a `cycles_limit`
    // computed from `time_to_cycles(machine().time())`. POM2 doesn't have
    // a global emu time; we recover the equivalent via `cpuCycleTotal` —
    // a running STOCK bus-cycle counter (the 6502's cycles converted through
    // `motorClock_`, so an accelerator does not spin the disk faster) that
    // `advanceCycles(n)` bumps before calling `lss_sync(0)`. The LSS limit
    // is `cpuCycleTotal*2 + extra`.
    //
    // A port of MAME's algorithm on LSS cycles instead of attotime; POM2
    // adds the per-revolution anchor roll, the noise of a flux-less track,
    // the empty drive and its own sequencer (lssSync).
    uint64_t lssCycle       = 0;
    uint64_t cpuCycleTotal  = 0;
    // Not state: in no snapshot, session or rewind frame (headTrail()).
    pom2::HeadTrail headTrail_[kDriveCount]{pom2::HeadTrail{pom2::TrailClock::counter(&cpuCycleTotal)},
                                            pom2::HeadTrail{pom2::TrailClock::counter(&cpuCycleTotal)}};
    static constexpr uint64_t kNeverRead = UINT64_MAX;
    std::array<uint64_t, kDriveCount> lastReadCycle_{kNeverRead, kNeverRead};

    // MAME `floppy_image_device::m_revolution_start_time`, one per drive.
    // Set on a motor-on transition to `lssCycle - stoppedPosition[d]` (MAME's
    // `mon_w(false)` — fires from `control() case 0x9 MODE_IDLE→ACTIVE`
    // and on the *new* drive in `selectDrive()` when the controller is
    // already spinning). Kept `kNeverRev` while the drive's motor is off
    // (MAME stores `attotime::never`). The disk angular position is
    // `(lssCycle - revolutionStartLssCycle[d]) mod track_period_lsscycles`,
    // computed inside `DiskImage::getNextTransition`.
    //
    // Why per-drive: MAME's `revolution_start_time` lives on the
    // `floppy_image_device`, not on the `wozfdc_device`. When the user
    // does `$C0EA / $C0EB` to switch drives mid-spin, each drive's disk
    // remembers its own angular position; the previously-selected drive's
    // disk does NOT freeze when the controller looks away. POM2 used to
    // collapse this into the single global `lssCycle`, which fell apart
    // when a head step on the active drive made the new track's period
    // differ from the old one (the modulo wrap suddenly snapped angular
    // position to a stale slot). See `DiskImage::getNextTransition` for
    // the angular-position computation.
    static constexpr int64_t kNeverRev = -1;
    int64_t revolutionStartLssCycle[kDriveCount] = { kNeverRev, kNeverRev };

    /// [D] MAME `floppy_image_device::m_stopped_position`, added by
    /// `bc9aec5a` (2026-10-03, "Resume the disk at its stopped angular
    /// position when the motor restarts"). Until then upstream re-anchored
    /// the revolution on the motor-on instant, and POM2 ported that: the
    /// disk TELEPORTED to angular zero on every spin-up, which no spindle
    /// does. Per drive, like the anchor; captured when the motor stops,
    /// consumed when it starts, zeroed by a reset (upstream `device_reset`).
    /// `docs/audits/parite-floppy-2026-11-01.md`, constat 1.
    int64_t stoppedPosition[kDriveCount] = { 0, 0 };


    // MAME `write_buffer[32]` — flux event timestamps (LSS cycles)
    // captured from WRITE_DATA edge transitions during the active write
    // session. Flushed via `image.writeFlux(...)` either on Q7 falling
    // edge (control() $C0nE) or pre-emptively when write_position ≥ 30
    // (avoids ever hitting the assert at 32, mirroring MAME's flush
    // condition exactly).
    static constexpr int  kWriteBufferSize = 32;
    int64_t  writeBuffer[kWriteBufferSize] = {};
    int      writePosition  = 0;
    int64_t  writeStartTime = 0;       // LSS cycle of last splice start
    bool     writeLineActive = false;  // tracks WRITE_DATA edge state

    uint64_t writeFlushCount = 0;

    /// Recompute the card-wide latches derived from the currently mounted
    /// media: `serving13_` (13-sector boot PROM at $Cn00) and `useBitLss`
    /// (WOZ / 13-sector force the bit-level LSS). Called from BOTH
    /// insertDisk and ejectDisk — they describe the mounted set, so an
    /// eject has to be able to clear them again.
    void refreshMediaDerivedState(bool warnMissing13Rom);

    /// Splice the in-flight LSS write burst into the ACTIVE drive's image and
    /// clear the buffer. `selectDrive` does this on a drive swap; the media
    /// paths that abandon a write outside the normal Q7 falling edge —
    /// `insertDisk`, `flushPendingWrites` — must do it too, or the sector the
    /// controller is mid-way through writing is lost. No-op unless a write
    /// session is actually open on a loaded, write-back-enabled drive. A WOZ
    /// takes a window with no transition too (an erase), any image does
    /// with `evenEmpty` (a head step); DiskIICard_Cycles.cpp.
    void commitInFlightWrite(bool evenEmpty = false);
    /// Q7 falling: splice the burst, then put the head just after it.
    void endWriteBurst();

    // ── A disk changed in the middle of a sector write ─────────────────────
    // (DiskIICard_Cycles.cpp has the model and its grades.)
    /// At the Q7 rising edge: keep the track under the head as it is, for a
    /// sector image only (`preWrite_`), replacing that drive's record.
    void notePreWriteTrack();
    /// After a head step with Q7 high: keep the track the head arrived on as
    /// well, the first time this write reaches it.
    void notePreWriteStep();
    /// After a drive select (`selectDrive`, from `previous`): with Q7 high
    /// the write goes on over the drive now selected, which takes a record
    /// as at a Q7 rise. One line in selectDrive, the rest here.
    void notePreWriteSelect(int previous);
    /// The write on `drive` is cut before its sector is complete by what
    /// takes the head away from it — the drive deselected with Q7 high, the
    /// spindle stopped under it (a RESET included): on a writable sector
    /// image, each torn track gets the sector being written back as the
    /// write found it, every sector it completed staying written.
    void cutPreWrite(int drive);
    /// A write starts on `drive` (a Q7 rise, or the drive selected while Q7
    /// is high): its record is replaced by the track under the head.
    void takePreWriteRecord(int drive);
    /// Put the sector being written back from the kept copy on each torn
    /// track of `drive` (one where a sector no longer decodes), keeping the
    /// live track aside. False, touching nothing, unless the controller is
    /// writing to `drive`, a writable sector image.
    bool usePreWriteTracks(int drive);
    /// Give the tracks `usePreWriteTracks` changed their live contents back:
    /// the write may go on.
    void keepLiveTracks(int drive);
    /// `drive`'s medium is changing: forget its `preWrite_`, and end the
    /// write in progress there as Q7 falling would, minus the splice (the
    /// burst so far is already on the outgoing medium).
    void endWriteForMediaChange(int drive);
    /// A rewind restore just landed (loadSnapshotState): keep `preWrite_`
    /// only for a state inside the same write, back on this timeline.
    void keepPreWriteAcrossRestore(uint64_t cardTimeBefore);
    /// After any restore: an open write on a sector image records on.
    void resumePreWriteRecording();
    /// A session's or SDK state's PREWRITE entry, or a rewind frame's
    /// (appendPreWriteRecord), onto the drives and runtime already restored,
    /// replacing that drive's record. False, `error` set and no record kept
    /// for it, on anything this build would not have written.
    bool loadPreWriteRecord(const uint8_t* data, std::size_t len, int version, std::string& error);
    void forgetPreWrite(int drive) {
        preWrite_[std::size_t(drive)].clear();
        preWriteOpen_[std::size_t(drive)] = false;
        ++loadSaveEvents_;
    }
    void forgetPreWrite() { for (int d = 0; d < kDriveCount; ++d) forgetPreWrite(d); }
    /// Per drive, the tracks the write that began last on it has reached,
    /// each as it was when the head first wrote over it in that write. Kept
    /// after the write ends (Q7 falls, the other drive is selected) until the
    /// next write starts on that drive or its medium changes: a Step Back may
    /// land inside that write. A rewind frame carries the open write's
    /// record beside the blob (appendReplayPacing), a session or SDK state
    /// in its PREWRITE section.
    struct PreWriteTrack {
        int track = -1;
        uint64_t since = 0;       ///< card time (`cpuCycleTotal`) of the copy
        bool exchanged = false;   ///< the copy's sector is in the image, `live` aside
        DiskImage::TrackBuffer nibbles{};   ///< the copy, never changed after it is taken
        std::vector<uint8_t> live;          ///< while `exchanged`: the live track
        int end = -1;   ///< legacy gate: the last slot this write laid here (-1 unknown)
        /// Card time of the advance that last set `end`: a restore to a time
        /// at or after it, on this timeline, finds `end` already there
        /// (keepPreWriteAcrossRestore). Not in any state.
        uint64_t endAt = 0;
    };
    std::array<std::vector<PreWriteTrack>, kDriveCount> preWrite_{};
    /// The write that began last on the drive is recorded (a sector image):
    /// a step with Q7 high adds the track it reaches. Tracks the image does
    /// not have (35 and on: a 40-track DOS, a copier) are never recorded.
    std::array<bool, kDriveCount> preWriteOpen_{};
    /// Did the last restored blob's tracks go onto each drive? No when it
    /// holds another disk, whose tracks the frame's record is not about.
    std::array<bool, kDriveCount> frameTracksApplied_{};
    /// The last slot the write laid on `kept`'s track: the legacy gate's
    /// own count (`end`), the LSS burst's framing otherwise; -1 unknown.
    int writeEndOn(int drive, const PreWriteTrack& kept) const;
    /// After a legacy-gate advance that wrote: the slot it reached, on the
    /// current track's record.
    void noteLegacyWriteEnd();
    /// The furthest card time reached since the last record was taken: a
    /// restore inside [first copy, reach] lands on that record's timeline.
    uint64_t preWriteReach_ = 0;
    /// The save made for a session load (noteWriteSavedForLoad): the stamp
    /// it holds for, `valid` false = none. `loadSaveEvents_` counts what may
    /// change the disk besides a splice (a write start, a record dropped, a
    /// restore), `writeFlushCount` the splices.
    LoadSaveStamp savedForLoad_{};
    bool savedForLoadValid_ = false;
    uint64_t loadSaveEvents_ = 0;

    void handleSwitchAccess(uint8_t low4);
    void switchAccess(uint8_t low4);

    // ── The head trace (OS-call trace "DISK" lines; cardTrace() set) ──────
    /// Compare the state an access found with the one it left, and say what
    /// changed: a seek (consecutive steps one way are one line, closed by
    /// the next read of the data latch, a turn, a motor or drive change), the
    /// spindle starting, a drive select, the start of a write. "motor
    /// stopped" comes from the 556 delay running out (DiskIICard_Cycles.cpp):
    /// RWTS switches the motor off after every sector, and the drive keeps
    /// turning through the next one, so the commands themselves are noise.
    void traceSwitch(uint8_t low4, int drive, int head, bool motorWas, bool writeWas);
    void flushSeekRun();
    bool spinning() const { return useBitLss ? active != MODE_IDLE : motorOn.load(); }
    struct SeekRun { bool open = false; int drive = 0, from = 0, to = 0, dir = 0; };
    SeekRun seekRun_;
    /// The head held against track 0 while the phases sweep (a boot PROM's
    /// or an RWTS's recalibration) moves 0 → 0.5 → 0 over and over: one
    /// line, with the count, instead of one per bounce.
    int recalBounces_ = 0;
    void flushRecal();
    void traceLine(const std::string& line);
    /// MAME `floppy_image_device::seek_phase_w`: settle the head into the
    /// well of the current 4-bit magnet pattern, capped at ±4 quarter-
    /// tracks per call. Called (via handleSwitchAccess → switchAccess/control)
    /// on every phase soft-switch hit, rising AND falling, while the drive is
    /// enabled — not with the motor off — and by driveSeesPhases.
    void seekPhaseW(int phases);
    /// The last head step, held for a stepper's response time: the opposing
    /// magnet energised, or every magnet released, within
    /// `kStepperResponseCycles` cancels it (see seekPhaseW). Its click is
    /// queued only once the step stands.
    ///
    /// The release: two adjacent magnets hold a head on a quarter track, and
    /// a program can only drop them one after the other; the one left alone
    /// for a few cycles does not get the rotor moving. Until 2026-12-12 the
    /// head followed it, half a step away.
    /// [B] Sather, Understanding the Apple IIe p. 9-13, footnote (page
    ///     image): two adjacent phases on settle the head "approximately
    ///     midway between them"; they "must be turned off in rapid sequence
    ///     if one of them is phase 1, the drive is unmodified, and data is to
    ///     be written on the quarter track".
    /// [A] (by report) AppleWin GH#1110 (burniouf, 2022-06-15): A2osX drops
    ///     them a few cycles apart, and its 3/4-track disks work on several
    ///     real drives; an older Disk ][ misses a few tracks going outward.
    /// [D] AppleWin Disk.cpp:573-609 @ d3c98bae does it for 10 cycles.
    /// [B] N. Leung, Software Control of the Disk II or IWM Controller
    ///     (Apple, 1984-04-26) p. 7 and Fig. 2 (page images): a one-track step
    ///     holds its first phase 11.5 ms and its last 36.6 ms (25 ms of it
    ///     settling); the shortest pulse of a seek from 0 to 9 is 8.5 ms.
    /// [B] Apple Disk ][ data sheet (Nov. 1981, A2F0043) p. 2 (page image):
    ///     track to track 25 ms, across all tracks 600 ms.
    /// [B] Sather, Understanding the Apple II p. 9-13 (page image): "approximately
    ///     20 milliseconds for motor response after turning a phase on".
    /// [F] The 256, far under those: no source gives the shortest pulse that
    ///     moves a rotor. Settled by: VALIDATION-001.
    static constexpr uint64_t kStepperResponseCycles = 256;   // 0.25 ms
    struct PendingStep {
        uint64_t cycle = 0;
        int      drive = -1;        // -1 = none
        int      from  = 0;
        int      to    = 0;
        bool     click = false;
    } lastStep_;
    void confirmLastStep();
    /// The head of `drive` has just moved from one quarter-track to another:
    /// keep the platter at the same ANGLE under it (DiskIICard.cpp).
    void carryAngleAcrossStep(int drive, int fromQt, int toQt);
    /// The stand-in period of a quarter-track that holds no cells, in LSS
    /// cycles: the WOZ reference's 51,200 bits at 4 µs.
    static constexpr int64_t kEmptyTrackPeriodLss = 51200 * 8;
    // Legacy 32-cycle gate body, retained as a fallback when no P6 PROM
    // is loaded.
    void legacyAdvance(int cycles);

    // //c / //c+ on-board IWM. Non-owning. When set, DiskIICard
    // forwards floppy + head-position changes via `iwm_->setFloppy`
    // so the IWM state machine stays in lock-step with the active
    // drive. This mirroring has NO upstream counterpart: [D] MAME's
    // `phases_w` (`apple2e.cpp:725-731` @ tag `mame0289`) only calls
    // `seek_phase_w`, and `set_floppy` happens solely in
    // `recalc_active_device` (778) on a DRIVE change, never on a head
    // step. POM2 needs it because it splits the 5.25" path
    // (DiskIICard) from the IWM, which upstream does not
    // (`docs/audits/parite-apple2e-2026-11-01.md`).
    pom2::IWMDevice* iwm_ = nullptr;
    void pushIwmFloppy();

    // ── MAME wozfdc API ─────────────────────────────────────────────────
    //
    // Ports of `wozfdc_device::lss_start()`, `lss_sync(extra)`, and
    // `control(offset)` ([D] wozfdc.cpp:236-329, :346-437 @ mame0289): the full Disk II
    // controller behaviour as MAME models it: per-LSS-cycle PROM lookup,
    // per-cycle WRITE_DATA toggle detection, and flux event splicing on
    // mode transitions. Where the schematic says otherwise they diverge on
    // purpose, and say so at the definition (lssStart: Q6/Q7 and the state
    // bits at enable).
    void lssStart();
    /// MOTOR ON low ("DRIVES OFF"): the sequencer's six flip-flops clear,
    /// the data register holds (DiskIICard_Sequencer.cpp has the wiring).
    void clearSequencerFlipFlops();
    void lssSync(uint64_t extraCycles = 0);
    void control(int offset);
    /// [D] MAME `floppy_image_device::writing_disabled` (floppy.cpp:1202-1207 @
    /// f34f0250):
    ///
    ///     return m_wpt || (m_phases & 2);
    ///
    /// On a Disk II the write-enable line and stepper phase 1 share the
    /// analog card's write gate, so an energized phase 1 inhibits the write
    /// current no matter what the sequencer is doing — the interlock that
    /// stops a head in motion from scribbling across the surface. POM2
    /// checked the write-protect half (`DiskImage::writeFlux` bails on a
    /// physically protected medium) and not the phase half.
    /// [B] Sather, Understanding the Apple II (1983), p. 9-13 (archive.org
    ///     OCR text): "if phase-1 is left on, the drive will behave as if a
    ///     write protected disk is installed."
    /// [B] Apple 050-0007-H, Disk II analog board (page image): the write-
    ///     protect switch returns to phase 1 ("WP RET"), W PROT is pulled up,
    ///     and it also disables the 74LS125 that passes /WR REQ. One wire for
    ///     gate and sense: switch open OR phase 1.
    /// [B] Later drives differ, UniDisk 5.25 (050-5013-C) and DuoDisk
    ///     (050-5014-D) (page images): phase 1 blocks the write, but the sense
    ///     line is the optical sensor alone. POM2 models the Disk II.
    ///
    /// Sampled at each splice, as [D] MAME @ f34f0250 does (write_flux tests
    /// writing_disabled() on every call, floppy.cpp:1214). MAME master
    /// (after mame0289) samples it once in `write_start` and latches it in
    /// `m_writing` (floppy.cpp:1310-1321 @ 734fee1168). The two differ only
    /// if a phase moves mid-write, which no controller does.
    bool writingInhibited() const {
        return (drivePhases_[activeDrive] & 0x2) != 0 ||
               images[activeDrive].isWriteProtected();
    }

    /// [A] S. Elliott, Applefritter comment 110997 (2025-03-09), Monitor
    /// capture on an original controller and 20-pin Disk II. With Q6 high,
    /// phase 1 gives $FF at $C0E8 and clearing it reads $7F at $C0E2.
    /// See diskii_drives_off. The Floppy Emu in the same capture gave $FF
    /// on release. This is separate from the write-inhibit circuit above.
    /// [D] MAME
    /// `floppy_image_device::wpt_r()` (floppy.cpp:803-806 @ f34f0250):
    ///
    ///     return m_wpt || (m_phases & 2);
    ///
    /// Same wire, same expression as `writingInhibited()` above, and that is
    /// the point: the write gate and the sense line are one signal on the
    /// analog card. POM2 modelled the inhibit half and left the sense half
    /// reading the medium's flag alone (bug hunt 4 #12), so a guest that
    /// probed with phase 1 still energized was told "writable" and then had
    /// its write current silently gated off. RWTS drops all four phases
    /// before it asks, which is exactly why the divergence went unnoticed.
    ///
    /// An empty drive has no medium to inhibit anything: it reads write-
    /// ENABLED at every site, whatever the host's write policy (see
    /// senseWriteProtect below) — the measurement is at the $C0nE gate in
    /// DiskIICard.cpp ([A] AppleWin issue #1433). Until 2026-12-03 the
    /// register hooks added `!isLoaded()` and disagreed with the sequencer.
    bool senseWriteProtect() const {
        // The MEDIUM's sense, not the write gate: writingInhibited() folds in
        // the host's write policy (`!writeBackEnabled`), which an EMPTY drive
        // must not report — it read "protected" under
        // POM2_MEDIA_WRITE_DEFAULT=protected, i.e. under every ctest.
        const DiskImage& img = images[activeDrive];
        return (drivePhases_[activeDrive] & 0x2) != 0 ||
               (img.isLoaded() && img.isWriteProtected());
    }

    /// [B] Apple IWM spec rev 19 p. 9: D7 samples SENSE, D5 reports
    /// either enable active (including motor coast), D0-D4 mirror mode.
    /// Shared WRPROT (Apple 050-0093-A sheet 3) rises via the IWM
    /// 10 kOhm pull-up [B] 343-0041-A sheet 12, note 1.
    /// [A] UncleBernie, Applefritter #111029,
    /// rev A comparison. [F] Use the settled level even on the release
    /// cycle. An enabled empty //c drive still follows Disk II [F].
    uint8_t iwmStatus() const {
        const bool enabled = motorOn.load();
        const bool sense = !enabled || senseWriteProtect();
        return static_cast<uint8_t>((sense ? 0x80 : 0) |
                                    (enabled ? 0x20 : 0) | (iwmMode & 0x1F));
    }

    /// A drive with no disk: the sequencer stepped with no read pulse up to
    /// the caller's target (see the definition for the evidence).
    void stepEmptyDrive(uint64_t extraCycles);
    /// One P6 PROM op applied to `address` and `lssData`.
    void applyLssOp(uint8_t op);
    /// The legacy 32-cycle gate's equivalent: what the read amplifier makes
    /// of unmagnetised surface. See the call site in `legacyAdvance`.
    uint8_t legacyNoiseNibble() const;
    uint8_t legacyShiftRegister() const;   // between two nibbles (Cycles.cpp)
    bool    iwmHoldsNibble() const;        // the IWM's asynchronous mode (same file)
    void    iwmLatchNibble();
    uint8_t iwmTakeNibble();

    // ── The IWM register hooks answer only on an IWM host (was a known divergence until 2026-09-07) ──
    //
    // $C0nC (Q7 high), $C0nE (Q6 high) and $C0nF (Q6 high) are answered
    // below as IWM registers — write-handshake, status-with-mode-echo, and
    // the mode latch. That is right on the 32 KB //c (rev 0/3/4) and the
    // //c+, whose firmware drives slot 6 as an IWM and reaches this card
    // whenever `IIcClassProfile::ioReadIWM` falls through to it. It is wrong
    // on a ][+ / //e: [D] MAME's `wozfdc_device` has no mode register at all and
    // reads $FF at every odd offset (wozfdc.cpp:204-216 @ mame0289), so a protection that reads
    // $C0nE under Q6 gets `wpt | iwmMode` — and `iwmMode` is whatever the
    // guest last wrote through `STA $C08F,X`.
    //
    // Gated on `iwmHost_` (2026-09-07): the card cannot tell the machine class
    // by itself (`setIWM` is bound on every profile), so the flag is
    // pushed in by `SlotCardFactory`, which knows the profile, and defaults
    // to on for hand-built cards.

public:
    /// Debug-only: dump the last N $C0EC reads with their cycle stamp +
    /// byte value to stderr. Intended for `hero_probe` / boot-dump
    /// diagnostics — set `POM2_DEBUG_DISK_READS=1` to enable capture.
    void dumpRecentReads(size_t maxEntries = 256) const;
private:
    // Ring of (cpuCycleTotal, lssData, qt) at each $C0EC read.
    // Populated only when `POM2_DEBUG_DISK_READS=1`.
    struct ReadLog {
        uint64_t cycle;
        uint8_t  data;
        uint8_t  qt;
    };
    mutable std::vector<ReadLog> readLog_;
    mutable size_t               readLogCursor_ = 0;
    static constexpr size_t      kReadLogCap    = 4096;

    /// MAME `wozfdc_device::control()` cases 0xa/0xb — drive_select
    /// switch. When the motor is on (`active != MODE_IDLE`), MAME calls
    /// `floppy->mon_w(true)` on the old drive (commits in-flight writes,
    /// remembers its angle) and `floppy->mon_w(false)` on the new drive,
    /// which resumes at the angle it stopped at (MAME bc9aec5a). POM2's
    /// equivalent: flush the write window to the old drive, remember its
    /// angle, anchor the new one at its own; `lssCycle` keeps running.
    /// No-op if `newDrive == activeDrive`.
    void selectDrive(int newDrive);

    // Boot-trace one-shot flags (POM2_DEBUG_DISK=1). Reset at onReset().
    struct {
        bool sawSlotRom     = false;
        bool sawDevSelect   = false;
        bool sawMotorOn     = false;
        bool sawFirstNibble = false;
    } trace;
};

#endif // POM2_DISK_II_CARD_H

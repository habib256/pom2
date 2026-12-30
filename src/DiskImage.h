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

// DiskImage — loads a 143 360-byte Apple II floppy image (.dsk / .do
// in DOS 3.3 logical sector order, or .po in ProDOS sector order) and
// pre-nibblizes it into per-track buffers ready for the Disk II
// controller to clock out. The on-disk physical sector layout is the
// same in both cases (16 sectors per track, GCR-encoded); the file
// format only changes which file offset maps to which physical sector
// via the skew table.
//
// On-disk layout per sector (~382 nibbles), repeated 16 times per track:
//
//   14 × $FF              sync gap
//   $D5 $AA $96           address-field prologue
//   8 × 4-and-4 nibbles   volume / track / sector / checksum
//   $DE $AA $EB           address-field epilogue
//   5 × $FF               inter-field sync gap
//   $D5 $AA $AD           data-field prologue
//   343 × 6-and-2 nibble  256 data bytes + final XOR checksum
//   $DE $AA $EB           data-field epilogue
//
// 6-and-2 packing (per "Beneath Apple DOS"): each input byte is split into
// the top 6 bits (256 "high" entries) and bottom 2 bits. The 86 "low" entries
// hold three bit-pairs each, packed with the pair-bits swapped for clean
// running-XOR checksum behaviour. On disk the 86 low nibbles are written in
// REVERSE order, then the 256 high nibbles in normal order, then one final
// checksum nibble. All output is run through a 64-entry GCR translate table
// that maps 6-bit values to valid disk bytes (always bit-7 set, no run of
// two zero bits — the constraints the Disk II's data-separator can recover).
//
// Read-only for now: the buffer is regenerated only on insert.

#ifndef POM2_DISK_IMAGE_H
#define POM2_DISK_IMAGE_H

#include "DiskSlotClass.h"
#include "MediaAutosave.h"
#include "MediaWritePolicy.h"
#include "WozLimits.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

/// Track storage is heap-backed: stack temporaries no longer carry 228 KiB
/// of nibble buffers, and moving an image transfers those buffers.
class DiskImage final : public pom2::AutosavedMedium
{
public:
    static constexpr int kTracks            = 35;
    static constexpr int kSectorsPerTrack   = 16;
    static constexpr int kSectorBytes       = 256;
    static constexpr int kBytesPerImage     = kTracks * kSectorsPerTrack * kSectorBytes; // 143360
    static constexpr int kNibblesPerTrack   = 6656;      // the buffer, and a .nib's track

    /// Nibbles on a SECTOR image's track: what one revolution holds. [B]
    /// Sather, Understanding the Apple II, ch. 9: 300 rpm, so 200 ms, and a
    /// bit cell of 4 CPU cycles: 204 100 cycles, 51 025 cells. [B] Apple
    /// Disk ][ data sheet (Nov. 1981, A2F0043) p. 2 (page image): "Average
    /// rotational delay: 100 msec", half that turn. [B] Shugart ES 30172-0
    /// (Aug. 1981) § 4.1.1 (page image) specifies the SA400's head at 300 ± 9 RPM,
    /// 194 to 206 ms a turn. [F] How far a given Disk II is from 300:
    /// settled by index-to-index timings on drives. POM2 lays 51 194, like
    /// most WOZ captures (51 200):
    /// 5808 nibbles of 8 cells and 473 self-sync bytes of 10 on a 16-sector
    /// track, 5603 and 637 on a 13-sector one ([B] Beneath Apple DOS ch. 3,
    /// text layer, and [C] DOS 3.2 INIT $BEE2-$BEF0, a 36-cycle loop:
    /// its own sync bytes are 9 cells; POM2's 10 read the same through the
    /// 16-sector P6 it runs and through the 341-0010). The slots from there to
    /// kNibblesPerTrack hold $00 and are not on the track. Until 2026-12-13
    /// they held sync bytes and a turn lasted 215 ms: ProDOS's formatter,
    /// which measures the drive, answered "DISK II DRIVE TOO SLOW"
    /// (AppleWin GH#125; STORAGE-010).
    static constexpr int kSectorTrackNibbles   = 5808 + 473;
    static constexpr int kSectorTrackNibbles13 = 5603 + 637;
    static constexpr int64_t kTurnLssCycles    = 51'200 * 8;   // one revolution

    // Pre-DOS-3.3 (DOS 3.1/3.2/3.2.1) 13-sector, 5-and-3 GCR. A whole
    // .d13 / .dsk image is 35 × 13 × 256 = 116480 bytes. The 13-sector
    // track nibblizes shorter than 16-sector, so it fits in the same
    // kNibblesPerTrack buffer.
    static constexpr int kSectorsPerTrack13 = 13;
    static constexpr int kBytesPerImage13   = kTracks * kSectorsPerTrack13 * kSectorBytes; // 116480

    /// Quarter-track positions per WOZ TMAP (4 per whole track ×
    /// the 40 tracks a TMAP has room for). The LSS-side bit-cell / flux storage indexes on this
    /// granularity so .woz disks can expose distinct streams per
    /// quarter-track (Spiradisc / RWTS18 / Locksmith Fast Copy rely on
    /// this). Non-WOZ formats only carry whole-track data; quarter-track
    /// accesses on those alias down to the containing whole track.
    static constexpr int kQuarterTracks     = 160;
    /// [B] WOZ 2.1 reference, TRKS: the chunk opens with 160 TRK records.
    static constexpr int kWoz2TrkRecords    = 160;

    /// File-format sector ordering. Both produce the same on-disk physical
    /// sector layout — only the skew between file offset and physical
    /// sector P differs.
    enum class SectorOrder { Dos33, ProDOS };

    /// What the content-driven format detector decides a buffer is. The
    /// detector inspects the raw bytes (size, magic numbers, embedded
    /// header positions) and produces an `ImageKind` plus the offsets
    /// inside the buffer at which the payload starts and ends. Each kind
    /// has a matching loader path inside loadFile().
    enum class ImageKind {
        Unknown,       // detection failed; loadFile refuses with lastError
        Woz,           // .woz bit-cell native
        Dsk143k,       // 143 360-byte image, DOS 3.3 sector order
        ProDos143k,    // 143 360-byte image, ProDOS sector order
        Nib232k,       // 232 960-byte raw nibble stream (35 × 6656)
        CNib2,         // 223 440-byte raw nibble stream (35 × 6384)
        TwoImgDos,     // .2mg / 2IMG header wrapping DOS-skew payload
        TwoImgProDos,  // .2mg / 2IMG header wrapping ProDOS-skew payload
        TwoImgNib,     // .2mg / 2IMG header wrapping raw nibbles
        Dos32_13,      // 116 480-byte image, DOS 3.x 13-sector (5-and-3 GCR)
    };

    DiskImage();

    /// Load a .dsk / .do image (DOS 3.3 logical sector order), a .po
    /// image (ProDOS sector order), a .nib raw nibble stream (35 × 6656
    /// bytes, no encoding/decoding), or a .woz bit-cell image
    /// (Apple //e copy-protected disks; started as a port of MAME's
    /// `woz_dsk.cpp`, now `as_dsk.cpp`; read to the WOZ 2.1 specification — DEV.md
    /// § .woz). When `order` is omitted, the bytes decide (`detectFormat`):
    /// 2IMG / WOZ magic, else the size (.nib 232 960 or 223 440, 13-sector
    /// 116 480, sector image 143 360); a sector image's order comes from
    /// its contents (`sectorOrderIsProdos`), `.po` only a hint when they
    /// say nothing.
    /// Returns true on success. On failure `getLastError()` has details
    /// and the previously loaded image is left intact (the load goes
    /// into a scratch object and commits only on success).
    bool loadFile(const std::string& path);
    bool loadFile(const std::string& path, SectorOrder order);
    SectorOrder getSectorOrder() const { return sectorOrder; }
    /// True when the order came from `loadFile(path, order)`, not the sniff:
    /// a same-file re-read (DiskIICard::installDisk) must keep it.
    bool sectorOrderForced() const { return sectorOrderForced_; }
    /// 13-sector (pre-DOS-3.3) when true. Lets DiskIICard serve the
    /// 341-0009 boot PROM instead of the 16-sector one.
    bool isNib() const { return nibFormat; }
    int  sectorsPerTrack() const { return sectorsPerTrack_; }
    bool is13Sector() const { return sectorsPerTrack_ == kSectorsPerTrack13; }
    /// True iff the image was loaded from a .woz file. WOZ images are
    /// bit-cell-native: the legacy 32-cycle nibble gate cannot decode
    /// them; DiskIICard forces the LSS path on insert.
    ///
    /// Write-back IS implemented (saveDirty splices the dirty quarter-
    /// tracks back into wozRaw; the header CRC32 is recomputed over the
    /// bytes that reach the file), and WOZ sits under the same
    /// writeBackEnabled / fileWriteProtected gate as .dsk/.nib. FLUX
    /// tracks are written too (DiskImageWozFlux.cpp).
    bool isWoz() const { return wozFormat; }

    /// Non-empty when the image loaded DAMAGED and is therefore held
    /// write-protected: a WOZ whose CRC32 does not match its contents, or
    /// whose TMAP / FLUX index names track records that cannot be read. The
    /// text says which. A damaged image still mounts — refusing it kept the
    /// user from the tracks that ARE readable — but nothing is written to
    /// it: a save would stamp a fresh CRC over the damage and make it look
    /// sound.
    const std::string& integrityWarning() const { return integrityWarning_; }

    /// What a WOZ 2 image says about the machine it is for: the reference's
    /// "Compatible Hardware" bit field (0 = says nothing) and its "Required
    /// RAM" in K (0 = unknown). Both 0 for every other format. See
    /// WozCompat.h for the bits and for the sentence built from them.
    uint16_t wozCompatibleHardware() const { return wozCompatibleHardware_; }
    uint16_t wozRequiredRamK() const { return wozRequiredRamK_; }

    /// Discard the loaded image. After eject, isLoaded() returns false
    /// and the controller will see the same "no media" behaviour as if
    /// the image had never been loaded.
    void eject();

    bool        isLoaded()       const { return loaded; }
    uint64_t    mountId()        const { return loaded ? lineage_ : 0; }
    const std::string& getPath() const { return path; }
    /// The file that holds the disk as the guest sees it: the image, or the
    /// sibling this mount saves to since another program changed the image
    /// (MediaAutosave.h, "External change"). What a remount must open — a
    /// slot rebuild, the next launch, a session's reopen. Remounting
    /// `getPath()` there put the other program's file back in the drive and
    /// the guest's next saves into it, while a diverted hard disk already
    /// came back as its copy.
    const std::string& persistedPath() const {
        return autosave_.divertedTo().empty() ? path : autosave_.divertedTo();
    }
    const std::string& getLastError() const { return lastError; }

    /// Read one nibble from `track` at buffer index `index`. `index` is
    /// wrapped modulo kNibblesPerTrack so the controller can advance the
    /// head cursor without bothering to wrap. Returns $FF (= sync nibble)
    /// when no image is loaded or the track is out of range.
    uint8_t nibbleAt(int track, int index) const;

    /// Write one nibble at `track[index]`. Marks the track dirty so a
    /// subsequent saveDirty() will persist it back to the source file.
    /// No-op when no image is loaded or the track is out of range.
    void writeNibbleAt(int track, int index, uint8_t value);

    /// Erase the whole surface to unmagnetised: no address fields, no data
    /// fields, no sync — a diskette as it leaves the factory, before any
    /// INIT has been near it.
    ///
    /// This is NOT what a zero-filled .dsk gives you. Every loader
    /// NIBBLIZES on insert, so a 143 360-byte file of zeros mounts as a
    /// perfectly formatted disk whose 560 sectors happen to hold zeros:
    /// RWTS finds every address field and reads it happily. A brand-new
    /// diskette has no address fields at ALL, and that is a different
    /// medium — the one a format has to create rather than overwrite.
    ///
    /// Modelled as it is on the surface: every nibble $00, so every cell is
    /// a 0 and the track carries ZERO flux events. Reads then take the two
    /// paths MAME takes over unmagnetised media — `getNextTransition`
    /// answers `kFluxNever` and `DiskIICard::lssSync` takes
    /// read-amplifier noise from `blankTrackPulse`, or, once a format has written part of the
    /// track, the weak-zone pulse train (`kWeakGapLss`, the WOZ reference's
    /// 4-cell window) fills what is still blank. RWTS answers
    /// I/O ERROR to every read, and a real format writes the address fields
    /// through `writeFlux` exactly as it would on iron.
    ///
    /// Marks NOTHING dirty. An unformatted track has no sector to decode,
    /// so a dirty one would make `saveDirty()` refuse the whole save — and
    /// with it every eject, swap and flush of the drive. The tracks the
    /// guest formats are dirtied by `writeFlux` and written back as usual;
    /// the ones it never reaches leave the file as it was. The UNFORMATTED
    /// state itself is not persistable in a .dsk/.do/.po (the container has
    /// no way to say "no address field here") — it lives from this call
    /// until the guest formats. A WOZ says it properly, with a TMAP entry of
    /// $FF, and is left alone here: its surface is `bitStream`/`wozRaw`,
    /// not the nibble buffer.
    ///
    /// No-op on a physically write-protected medium — you cannot erase a
    /// disk through a covered notch.
    void eraseSurface();

    /// Create an empty `kBytesPerImage`-byte 5.25" image at `path` — the
    /// BACKING FILE for a blank diskette, which is not the same thing as a
    /// blank diskette: mounted the ordinary way this file nibblizes into a
    /// perfectly formatted disk. `eraseSurface()` above is what makes the
    /// MEDIUM unformatted.
    ///
    /// REFUSES to overwrite an existing file, and the refusal IS the create
    /// (O_EXCL / _O_EXCL): "New blank disk" landing on a name the user
    /// already has is how somebody's only copy of a game turns into 143 KB
    /// of zeros, and there is no undo for it. A separate "does it exist?"
    /// check before an atomic rename was not enough — the rename replaces
    /// whatever got there in between. On refusal the caller picks another
    /// name; `pom2::createDiskette` (NewDiskette.cpp) generates names until
    /// one is free.
    ///
    /// Parent directories are created and the data is flushed to disk.
    /// Returns false with `error` filled in; a partial file it created is
    /// removed.
    static bool createBlankFile(const std::string& path, std::string& error);

    /// True while every track of the medium is blank — no flux anywhere,
    /// so nothing on it can be read. Goes false as soon as a format writes
    /// its first track. Cheap: scans the nibble buffers, no cache work.
    bool isSurfaceBlank() const;

    // ── Media snapshot (rewind) ─────────────────────────────────────────
    // The full nibble track buffers + dirty flags — what writeNibbleAt
    // mutates and reads derive from. Captured (by DiskIICard) only for
    // loaded, NON-write-protected, NON-WOZ images, so disk writes are undone
    // on a rewind. WOZ keeps its authoritative bit-stream in `wozRaw`, a
    // different store, so it is excluded (write-protected originals don't
    // need it anyway). The rewind delta codec keeps the cost near-zero until
    // a track is actually written.
    static constexpr std::size_t kMediaSnapshotBytes =
        static_cast<std::size_t>(kTracks) * kNibblesPerTrack + kTracks;
    void appendMediaSnapshot(std::vector<uint8_t>& out) const;
    void loadMediaSnapshot(const uint8_t* data, std::size_t len);
    /// The nibble-write framing per track (where a write burst stands in
    /// its cell grid), 32 bytes a track — the session encoding, shared by
    /// the rewind's D2S1 v6 tail. Without it a rewind into a burst resumed
    /// mid-nibble and corrupted the sector (bug hunt 2026-11-07).
    static constexpr std::size_t kWriteFramingBytes = static_cast<std::size_t>(kTracks) * 32;
    void appendWriteFraming(std::vector<uint8_t>& out) const;
    /// Validates every field first; false leaves the framing untouched.
    bool loadWriteFraming(const uint8_t* data, std::size_t len);
    void resetWriteFraming() { writeFraming.fill(WriteFraming{}); }
    /// Self-contained, physically protected media (DRO1 or DWO1).
    /// RAM-only; loading creates a detached medium with no writable host path.
    bool appendReadOnlySession(std::vector<uint8_t>& out, std::string& error) const;
    bool loadReadOnlySession(const uint8_t* data, size_t len, std::string& error);
    bool appendSessionMedia(std::vector<uint8_t>& out, std::string& error) const;
    bool loadSessionMedia(const uint8_t* data, size_t len, std::string& error, bool allowWritable);
    // SDK restore can bind the prepared snapshot to a host-selected working
    // copy. A snapshot's own bytes never provide the write-back path.
    // `live`: what the mount being replaced knew of that same file (the
    // stamp of its last read or write). Kept instead of the file's current
    // one, so a copy another program replaced meanwhile is still diverted at
    // the next commit, not taken as the baseline and overwritten — a restore
    // runs every frame under run-ahead (bug hunt 2026-11-25).
    // Its lineage too, so the mount keeps its place in the commit order and
    // a diversion already made: a fresh lineage diverted again on every
    // restore, a new sibling each flush. Only a writable mount of the same
    // copy counts (a read-only one never wrote it).
    bool bindSnapshotBacking(const std::string& backing, const DiskImage* live = nullptr);
    const pom2::MediaFileStamp& fileStamp() const { return fileStamp_; }
    bool sessionCaptureReady() const { return !autosave_.inFlight(); }
    bool isSessionMedia() const { return detachedSession_; }
    /// The guest may write, nothing reaches the host file: what a state
    /// restore gives a medium with no working copy, for a mount.
    void detachFromHost() { detachedSession_ = true; }
    size_t sessionStorageBytes() const;
    bool hasPendingWriteBack() const { return (anyDirty && !detachedSession_) || bool(autosave_.inFlight()); }
    /// A commit made outside the autosave — the save a session load makes
    /// first (SessionMachine.cpp) — went to a `.guest-…` sibling: this mount
    /// saves there from now on, as `saveDirty` does it (MediaAutosave.h,
    /// "External change"). Only on the mount the capture came from.
    void noteDiversionFor(uint64_t lineage, const std::string& sibling) {
        if (loaded && lineage != 0 && lineage == lineage_) autosave_.noteDiversion(sibling);
    }
    /// Slots in use on `track`. A .nib's is the file's 6656 until a guest
    /// writes a whole turn of it (cutToOneTurn); a sector image out of a
    /// session saved before 2026-12-13 has 6656 too (its tail is sync).
    int trackNibbles(int track) const {
        if (track < 0 || track >= kTracks) return kNibblesPerTrack;
        if (nibFormat) return nibTrackNibbles(track);
        return surfaceNibbles(tracks[static_cast<std::size_t>(track)], is13Sector());
    }
    /// The byte-level gate laid a nibble in `slot` (DiskIICard::legacyAdvance):
    /// the slot the head is at, which moves when that made a whole turn.
    int laidByGate(int track, int slot);
    /// The slot the LSS write burst on `track` laid its last nibble in, when
    /// that burst was framed at or after LSS cycle `since`; -1 otherwise.
    int lastFramedSlot(int track, int64_t since) const {
        if (wozFormat || track < 0 || track >= kTracks) return -1;
        const auto& fr = writeFraming[static_cast<std::size_t>(track)];
        if (fr.nibbleIdx < 0 || fr.nextCycle < since) return -1;
        const int n = trackNibbles(track);
        return (fr.nibbleIdx + n - 1) % n;
    }
    /// Whether the background autosave would capture this medium now: guest
    /// writes not in the file, and a save allowed to take them. The ONE
    /// expression both polls use (DiskImage_WriteBack.cpp) — the Disk II's
    /// held poll asks it too, rather than the protection flags, which do not
    /// match it (the notch, `hostReadOnly_`, does not stop a capture).
    bool autosaveCaptureOwed() const {
        return !detachedSession_ && loaded && anyDirty && writeBackEnabled && !fileWriteProtected;
    }

    // ── LSS bit-cell stream ─────────────────────────────────────────────
    //
    // The Disk II's Logic State Sequencer reads bit cells, not nibbles —
    // each cell is 4 µs on real hardware. Sync $FF bytes carry two
    // trailing zero cells (10 cells total) so the byte boundary slips by
    // 2 bits per sync gap; this is what lets the LSS *lose* alignment
    // during a sync run and *re-sync* on the next data prologue's leading
    // 1-bit. Without this padding, a soft-LSS that always emits 8 cells
    // per byte stays aligned forever — DOS / ProDOS RWTS still works
    // (they probe the latch one byte at a time) but Copy II Plus's RWTS
    // and any copy-protection that bit-bangs $C0EC fails.
    //
    // Standard .dsk/.do/.po expansion (computeSyncRunWidths):
    //   • each $FF in a run of kSyncMinRun (5) or more $FFs → 10 cells
    //   • any other byte, a shorter $FF run included        → 8 cells
    // .nib: only the $FFs of a run that ends on $D5 are 10 cells, as in
    // MAME's a2_nib_format (computeNibSyncWidths, STORAGE-010).

    /// The whole track a head at quarter-track `qt` reads and writes on a
    /// format that carries whole tracks only: 4k, 4k+1 and 4k+2 are track
    /// k, 4k+3 is track k+1 — the head is three quarters of the way there.
    /// [D] AppleWin's `PhaseToTrack` (DiskImageHelper.h:85 @ d3c98bae, `ceil(phase) >> 1`
    /// on half-track phases) gives exactly this. MAME leaves the off-track
    /// positions of a .dsk empty, and their writes never reach the file.
    /// Rounding 4k+3 DOWN (the old `qt & ~3`) wrote fields naming k+1 into
    /// track k, which the sector save then refused to decode.
    static int wholeTrackOf(int qt) { return (qt + 1) >> 2; }

    /// A head EXACTLY between two tracks (4k+2). On a format that carries
    /// whole tracks only, a write made there has nowhere to go — and it must
    /// not go to track k: until 2026-12-03 it REPLACED that track's stream
    /// (a nibble copier or a protection writer stepping to track 2.5 wiped
    /// track 2, and the next sector save refused the disk).
    /// [B] Shugart ES 30172-0 (Aug 1981), head of the SA390/400/400L, § 2.0
    ///     sheet 4 (page image): a data track 0.0125 in wide between two
    ///     0.007 in tunnel-erase bands; the pitch is 1/48 = 0.0208 in. So a
    ///     write at k+1/2 rewrites or erases about 73 % of the width of BOTH
    ///     neighbours (derived, the bands taken as touching the data).
    /// [B] Apple, Disk ][ Technical Procedures (1982), Head Radial Adjustment
    ///     (text layer): the mechanism is SHUGART or ALPS. ALPS head: unknown.
    /// [D] MAME: a .dsk's off-track writes "never reach the file"; Casso
    ///     a1553776 (2026-11-26) stopped replacing the whole track too.
    /// [F] Whether the quarter left still decodes, and what a read AT the
    ///     half track returns. Settled by: a flux capture after such a write.
    ///     POM2 keeps both tracks whole, unlike the drive, to protect the
    ///     image, and drops the half-track data; a WOZ keeps it.
    static bool betweenTracks(int qt) { return (qt & 3) == 2; }
    /// A write refused for that reason: said once per image object.
    void noteBetweenTracksWrite();

    /// Total bit-cell count for quarter-track `qt` (0..159). For non-WOZ
    /// formats, every quarter-track aliases to the stream of the whole
    /// track the head sits over (`wholeTrackOf`).
    /// For WOZ, each quarter-track has its own bit stream sourced from
    /// the matching TMAP entry. Standard 16-sector .dsk/.do/.po:
    /// 51 194 cells (kSectorTrackNibbles). .nib raw images: 53248 cells (6656 × 8) plus 2 per
    /// sync $FF that ends on a $D5.
    int trackBitLength(int qt) const;

    /// Read one bit cell (0 or 1) from quarter-track `qt` (0..159) at
    /// `bitIdx`. `bitIdx` wraps modulo trackBitLength(qt). First call
    /// per (image, qt) lazily expands the bit-cell cache; subsequent
    /// reads are O(1) array index. `writeNibbleAt` invalidates the
    /// containing whole-track's cache.
    uint8_t bitAt(int qt, int bitIdx) const;

    // ── MAME-style flux event view ──────────────────────────────────────
    //
    // Verbatim port of MAME's `floppy_image_device` flux model. A track is
    // a sorted list of flux transition timestamps. Each transition is one
    // physical flux orientation flip on the magnetic surface; the LSS's
    // PULSE input goes high for one LSS cycle when the head crosses one.
    //
    // Time unit: 1 LSS cycle = 0.5 µs (2 per CPU cycle). Per revolution =
    // `trackPeriod(track)` LSS cycles. For a stock 16-sector .dsk that's
    // ~440k LSS cycles (≈ 215 ms ≈ 280 RPM — slightly slow vs MAME's
    // 200 ms / 300 RPM but consistent across reads/writes within POM2).
    //
    // The flux array is derived lazily from the nibble buffer: each "1"
    // bit cell becomes one flux event at the cell center. Per-cell layout
    // matches the bit-cell stream above (8 cells/byte, 10 cells per $FF
    // in a sync run), so reads through the flux model and reads through
    // the bit-cell view produce identical PULSE timing for the same
    // nibble buffer. Cache invalidates on `writeNibbleAt` and `eject`.

    /// Per-quarter-track period in LSS cycles. Equal to
    /// `trackBitLength(qt) * 8`.
    int trackPeriod(int qt) const;

    /// The bus clock the controller's sequencer runs from — it steps twice
    /// per bus cycle, so this fixes how long an LSS cycle is, and with it
    /// where a WOZ FLUX track's 125 ns ticks fall on the LSS timeline
    /// (`fluxTicksToLss`). A drive tells its medium (DiskIICard); a bare
    /// image is NTSC. Changing it re-projects the flux tracks, lazily, one
    /// quarter track at a time on first use; bit tracks do not move.
    void setFluxClockHz(double busHz);
    int  fluxClockHz() const { return fluxBusHz_; }
    /// The NTSC bus clock, 14.31818 MHz / 14 — `POM2_CPU_CLOCK_HZ`, restated
    /// because CpuClock.h is a layer above this one (DiskIICard.cpp
    /// static_asserts the two agree).
    static constexpr int kNtscBusHz = pom2::wozlimits::kNtscBusHz;

    /// Sorted vector of flux event timestamps (LSS cycles, in [0, period)).
    /// Returns a static empty vector for out-of-range quarter-tracks.
    /// Lazy-built on first call; reused across calls until the underlying
    /// nibble or WOZ bit buffer changes.
    const std::vector<int>& fluxEvents(int qt) const;

    /// Unprojected WOZ FLUX data for the exact quarter-track. Positions and
    /// period are in 125 ns ticks. A zero period means there is no FLUX
    /// record here. The caller must hold the mounted image's state lock
    /// while reading or copying the positions.
    struct RawFluxTrack {
        int periodTicks = 0;
        const std::vector<int>* positions = nullptr;
    };
    RawFluxTrack rawFluxTrack(int qt) const;

    /// MAME `floppy_image_device::get_next_transition(from_when)` —
    /// returns the LSS-cycle timestamp of the next flux transition on
    /// quarter-track `qt` at or after `fromLssCycle`. Wraps across
    /// revolution boundaries: if the current revolution has no further
    /// events past `fromLssCycle`, the returned time is in the next
    /// revolution (so result ≥ fromLssCycle always). Returns
    /// `kFluxNever` only if the track has zero events (= unformatted
    /// quarter-track, which MAME reports as `attotime::never`).
    ///
    /// `revolutionStart` anchors the disk's angular position. The cell
    /// looked up is `(fromLssCycle - revolutionStart) mod track_period`
    /// — matching MAME `floppy_image_device::find_position`, which
    /// computes `(when - m_revolution_start_time)` modulo `m_rev_time`.
    /// Pass `< 0` to fall back to the pre-MAME-anchor behaviour
    /// (`fromLssCycle mod track_period`); this is used during boot
    /// before any motor-on transition has happened, and by the
    /// stand-alone bit-stream decoder smoke tests.
    static constexpr int64_t kFluxNever = INT64_MAX;
    int64_t getNextTransition(int qt, int64_t fromLssCycle,
                              int64_t revolutionStart = -1) const;
    /// The read amplifier's next false pulse at or after `fromLssCycle` over
    /// a quarter-track with no flux at all (`kFluxNever`): one candidate a
    /// 4 us cell, 30 % drawn, as in a weak zone (kWeakOnes has the source).
    /// A pure function of the time, so a rewind re-reads the same noise.
    static int64_t blankTrackPulse(int64_t fromLssCycle);
    /// A WOZ track's platter speed drifts a little on each revolution
    /// (DiskImageWozFlux.cpp). Off: the steady platter, for tests that pin
    /// exact cycles of sequencer logic rather than the drive.
    void setSpeedDrift(bool on) { speedDrift_ = on; }
    /// The transition before the speed drift, and which one it is: `rev` and
    /// `index` identify a flux event (index < 0 for a weak-zone pulse).
    int64_t nextTransitionRaw(int qt, int64_t fromLssCycle, int64_t revolutionStart,
                              int64_t& rev, int64_t& index, int64_t& pos) const;

    /// MAME `floppy_image_device::write_flux(start, end, count, transitions)`
    /// — splice a window of flux events into quarter-track `qt`. For
    /// non-WOZ formats this re-derives the nibble buffer at the whole
    /// track containing `qt` (cell-windowed flux→bit conversion); for
    /// WOZ formats it splices straight into `bitStream[qt]`.
    ///
    /// `revolutionStart` is the SAME angular anchor `getNextTransition`
    /// takes: MAME's write_flux maps start / end / every transition
    /// through `find_position(base, when)`, which is anchored on
    /// `m_revolution_start_time` ([D] MAME `imagedev/floppy.cpp`
    /// write_flux :1209-1243 + find_position :1067-1089 @ mame0289). Pass the
    /// drive's revolution anchor here so the spliced window lands at
    /// the angular position the read path would report for the same
    /// LSS cycle; `< 0` keeps the legacy unanchored reduction
    /// (`startLssCycle mod track_period`), matching getNextTransition's
    /// `revolutionStart < 0` fallback.
    void writeFlux(int qt, int64_t startLssCycle, int64_t endLssCycle,
                   int count, const int64_t* transitions,
                   int64_t revolutionStart = -1);
    /// The angle the head is at when that burst ends (-1: a WOZ at 32, no burst).
    int64_t burstEndAngle(int qt, int64_t endLssCycle) const;

    /// MAME `floppy_image_device::set_write_splice(when)` — informational
    /// hook the IWM calls (IWMDevice::controlAccess); currently a no-op for the Disk II
    /// path because the splice point is implicit in `writeFlux`.
    void setWriteSplice(int /*qt*/, int64_t /*lssCycle*/) {}

    /// True if any track has been written since load. Cleared by
    /// saveDirty() and load.
    bool hasUnsavedChanges() const { return anyDirty; }

    /// Decode whole tracks for read-only catalog access. For raw or 2IMG
    /// nibble images use the detected payload. The mask marks verified sectors.
    /// 35 tracks of 16 sectors in DOS order, or of 13 or 10 in address-field
    /// order. `layout` names what a stock DOS could not read (SectorFields.h):
    /// "SSG", "Nibbles Away II", "4-and-4 sectors", "own nibble table",
    /// "altered sector marks".
    static bool catalogSectors(std::vector<uint8_t> image, const std::string& path, bool nibbleImage,
                               std::vector<uint8_t>& sectors, std::vector<bool>& present,
                               std::string& error, std::string* layout = nullptr);

    /// True when every sector of `track` decodes from the nibble buffer —
    /// the test a sector image's save puts a dirty track to (rule 2 of
    /// DiskImage_WriteBack.cpp). False for a WOZ, whose surface is bits.
    bool trackHoldsEverySector(int track) const;

    /// Decode each dirty track back to the source-file format (.dsk/
    /// .do/.po: 16 logical sectors × 256 bytes per track; .nib: raw
    /// nibble buffer) and overwrite the source file. Returns true on
    /// success. On failure `getLastError()` has details. After save
    /// the dirty bits are cleared.
    bool saveDirty();

    /// For the medium's LAST owner, after its final save (MediaRescue.h):
    /// when that save failed and the file still lacks the guest's writes, the
    /// whole disk goes to a rescue copy — the format a diverted save writes,
    /// a `.recovered.woz` when a sector image's tracks no longer decode —
    /// and the dirty state is retired. No-op when nothing is owed. Returns
    /// the copy's path ("" when none was needed or none could be written).
    std::string rescueUnsaved(const char* tag);

    /// One nibble track, as the controller sees it.
    using TrackBuffer = std::array<uint8_t, kNibblesPerTrack>;
    /// The same, off a sector image's surface alone (a save's capture).
    static int surfaceNibbles(const TrackBuffer& t, bool thirteenSector) {
        // Asked on every $C0nC read of the byte-level gate: no loop.
        static constexpr std::array<uint8_t, kNibblesPerTrack - kSectorTrackNibbles13> kNone{};
        const auto n = static_cast<std::size_t>(thirteenSector ? kSectorTrackNibbles13 : kSectorTrackNibbles);
        return t.back() == 0 && std::memcmp(t.data() + n, kNone.data(), t.size() - n) == 0
                   ? static_cast<int>(n) : kNibblesPerTrack;
    }

    /// ── Two-phase write-back ────────────────────────────────────────────
    /// What `saveDirty` owes the file, lifted out so the file work can run
    /// with no lock held and without this object (the Disk II eject moves
    /// the image out; the background autosave keeps it mounted). A WOZ or a
    /// nibble image is captured as its complete payload; a sector image as
    /// its dirty tracks' nibbles, decoded at commit time on top of the file's
    /// current sectors. A dirty track goes in whole or not at all: if any of
    /// its sectors does not decode the commit is refused and the surface is
    /// saved beside the image as a WOZ (DiskImage_WriteBack.cpp).
    struct PendingWriteBack {
        enum class Kind { Whole, Sectors16, Sectors13 };
        bool                     valid = false;   ///< false → phase 2 no-ops
        uint64_t                 seq   = 0;       ///< see nextMediaCaptureSeq
        uint64_t                 lineage = 0;     ///< the mount it came from
        std::string              path;
        /// The file as this mount read it — what the commit checks before it
        /// replaces anything (MediaAutosave.h, "External change").
        pom2::MediaFileStamp     mounted;
        Kind                     kind  = Kind::Whole;
        std::vector<uint8_t>     header, trailer; ///< 2IMG / MacBinary envelope
        std::vector<uint8_t>     payload;         ///< Kind::Whole
        bool                     wozCrc = false;  ///< Whole: stamp the WOZ CRC32
        SectorOrder              order = SectorOrder::Dos33;
        std::vector<int>         trackNumbers;    ///< Sectors16/13: dirty tracks
        std::vector<TrackBuffer> trackNibbles;    ///< …and their nibbles
        /// Sectors16/13: ALL 35 tracks as the guest sees them. The dirty
        /// tracks alone are enough when they go on top of the file; they are
        /// not when the file may no longer be used as the base (a diverted
        /// mount) or when a track cannot be stored in this format at all and
        /// the surface is written out as a WOZ instead.
        std::vector<TrackBuffer> surface;
        std::string              summary;         ///< for the success log line
        /// The mount's hold token (MediaAutosave::holdToken): a sibling or a
        /// recovery copy this commit writes is held by the mount, so it
        /// cannot be mounted in another drive while this one saves there.
        /// Weak: a payload never keeps a dead mount's files held.
        std::weak_ptr<const void> holder;
    };

    /// Phase 1, with the lock: capture what `saveDirty` would write. Memcpy
    /// (plus the WOZ bit re-pack) — no syscall. Leaves the dirty flags alone.
    /// Returns false, with `getLastError()` set, when the capture is refused
    /// (a CNib2 track carrying data its layout cannot store, a WOZ track with
    /// no slot to go back into). True with `out.valid == false` means there
    /// is nothing to write (clean, write-back off, header-protected).
    bool takeWriteBack(PendingWriteBack& out);

    /// Phase 2, with NO lock held. Static: the image may be gone by now.
    /// `divertedTo`, when given, receives the sibling the guest's version
    /// went to because the image file had been changed by another program
    /// (empty otherwise) — the commit still succeeds then.
    static bool commitWriteBack(PendingWriteBack&& pending, std::string& error,
                                std::string* divertedTo = nullptr);

    /// The complete surface of a 5.25" disk as a WOZ 2 file: one bit-cell
    /// track per whole track, laid out as the read path expands the nibbles
    /// (10-cell sync). Lossless for anything a nibble buffer holds, which is
    /// what makes it the fallback when a track no longer fits a sector
    /// format. All-zero (unformatted) tracks are left out of the TMAP.
    /// `nibSync`: the surface came from a .nib, read with its own sync rule.
    static std::vector<uint8_t> buildWozFromSurface(
        const std::vector<TrackBuffer>& surface, bool thirteenSector, bool nibSync = false);
    /// IEEE CRC-32 as the WOZ header carries it (over bytes 12..EOF).
    static uint32_t wozCrc32(const uint8_t* data, std::size_t n);
    /// A WOZ2 TRK record's write capacity, 0 = damage (DiskImageWozFlux.cpp).
    static std::size_t woz2Capacity(std::size_t trksOff, std::size_t trksLen,
                                    std::size_t fileSize, std::size_t dataOff,
                                    std::size_t allocBytes, std::size_t used);
    /// The bytes [begin, end) a save may rewrite for the WOZ2 TRK record
    /// `record`: its bits, or a FLUX stream's whole capacity.
    /// `flux`: the record is read as a FLUX stream, not as bit cells.
    struct WozRecordSpan { std::size_t record, begin, end; bool flux = false; };
    /// Why a WOZ2 whose records were loaded into `spans` must be held
    /// read-only: a record's data on the TRK table, on the FLUX chunk's
    /// index (`fluxChunkOff`, 0 = none) or on another record's data. Empty
    /// when every record writes only its own bytes (DiskImageWozFlux.cpp).
    static std::string woz2RecordOverlap(std::vector<WozRecordSpan> spans,
                                         std::size_t trksOff, std::size_t fluxChunkOff);

    /// Background autosave (MediaAutosave.h), `stateMutex` held.
    std::shared_ptr<pom2::MediaCommitOperation>
    pollAutosave(pom2::MediaCommitExecutor& executor, bool force) override;
    /// The same poll with the capture HELD: a finished commit is collected
    /// and the quiet-period bookkeeping kept, but nothing is captured now.
    /// For a drive the controller is writing to — its surface holds part of
    /// a sector until the write ends (DiskIICard::writeSessionOpen).
    std::shared_ptr<pom2::MediaCommitOperation>
    pollAutosaveHeld(pom2::MediaCommitExecutor& executor);
    pom2::MediumPersistence persistence() const override;

    /// Effective guest protection combines file/container protection and
    /// the process write-back policy. MediaWritePolicy enables write-back
    /// by default; POM2_MEDIA_WRITE_DEFAULT=protected disables it. WOZ
    /// images use the same gate — when write-back is enabled and the INFO byte
    /// doesn't mark the source as physically write-protected, writes
    /// splice into `bitStream[qt]` and serialise back through
    /// saveDirty() (header CRC32 recomputed at commit).
    bool isWriteProtected() const {
        return fileWriteProtected || hostReadOnly_ || !writeBackEnabled;
    }
    /// PHYSICAL write-protect of the medium (WOZ INFO+2 / 2IMG WP flag),
    /// independent of the write-back toggle. On real hardware this signal
    /// inhibits the write current, so a WP disk can never be mutated — the
    /// write functions and saveDirty() honour it regardless of writeBackEnabled.
    bool isFileWriteProtected() const { return fileWriteProtected || hostReadOnly_; }
    bool isSectorReloadable() const {
        return !is13Sector() && !isNib() && !isWoz() &&
               (twoImgFormat || fileStamp().size == kBytesPerImage);
    }
    void setWriteBackEnabled(bool on) { writeBackEnabled = on; }
    bool isWriteBackEnabled() const { return writeBackEnabled; }
    /// The notch (MediaNotch.h): the host file's read-only bit, probed at
    /// load and re-applied here when the user flips it on a mounted disk.
    /// Kept apart from `fileWriteProtected` so clearing the notch cannot
    /// un-protect a WOZ / 2IMG whose header says protected.
    void setHostWriteProtected(bool on) { hostReadOnly_ = on; }
    bool isHostWriteProtected() const   { return hostReadOnly_; }

private:
    bool loadFileUnchecked(const std::string& path);
    bool loadFileUnchecked(const std::string& path, SectorOrder order);

    /// Sync-gap rule shared by expandTrackBits (cell-timeline expansion)
    /// and writeFlux (re-pack): a $FF inside a run of ≥ kSyncMinRun is a
    /// 10-cell self-sync nibble, everything else is 8 cells. ONE
    /// definition — the splice drifts silently if expander and writer
    /// ever disagree on the padded timeline.
    static constexpr int kSyncMinRun = 5;

    /// Fill `widths[kNibblesPerTrack]` with the per-nibble cell widths of
    /// `track`'s nibble buffer (8 or 10 per the kSyncMinRun rule above).
    /// Linear circular run-length scan — writeFlux runs this on every
    /// ~30-transition LSS flush under stateMutex, so it must stay O(N)
    /// and allocation-free (the old per-nibble ±4 neighbour probe was
    /// O(9N) plus a heap vector per flush).
    static void computeNibSyncWidths(const uint8_t* buf, uint8_t* widths, int count);   // MAME a2_nib_format
    /// The kSyncMinRun rule on one bare nibble buffer (sector formats).
    static void computeSyncRunWidths(const uint8_t* buf, uint8_t* widths, int count);
    void computeCellWidths(int track, uint8_t* widths) const;
    /// File sector index for physical sector `p` under `order`'s skew.
    static const int* logicalForPhysical(SectorOrder order);

    bool loaded = false;
    SectorOrder sectorOrder = SectorOrder::Dos33;
    bool        sectorOrderForced_ = false;
    int         sectorsPerTrack_ = kSectorsPerTrack;   // 16, or 13 for DOS 3.x
    bool nibFormat = false;
    /// True iff the source was the rarer 6384-byte/track NIB variant
    /// (`CNib2` in AppleWin's terminology). The on-disk format omits the
    /// last 272 sync nibbles per track; the runtime pads each track up
    /// to the standard 6656 with $FF so the rest of the controller and
    /// LSS pipeline stays oblivious. `saveDirty()` truncates back to
    /// 6384/track on write, so a round-trip preserves the source layout.
    bool cnib2Format = false;
    /// True iff the source carried a 2IMG / .2mg wrapper. The 64-byte
    /// (or longer, if comment/creator chunks follow) header is captured
    /// verbatim into `twoImgHeaderRaw` at load time; anything past the
    /// payload goes into `twoImgTrailerRaw`. Write-back re-emits both
    /// envelopes around the freshly composed payload so the file remains
    /// a valid 2IMG after the round-trip.
    bool twoImgFormat = false;
    std::vector<uint8_t> twoImgHeaderRaw;
    std::vector<uint8_t> twoImgTrailerRaw;
    /// Set when loadFile parses a .woz successfully. WOZ stores bit cells
    /// directly so loadWozBytes populates `bitStream[track]` instead of the
    /// nibble buffer; the existing `expandTrackFlux` derives flux events
    /// from the bit stream as usual. Writes splice into
    /// `bitStream[qt]` (writeWozBits) or the flux ticks (writeWozFlux) and are
    /// saved. Cleared on eject() / non-WOZ load.
    bool wozFormat = false;
    uint64_t betweenTracksWrites_ = 0;   ///< noteBetweenTracksWrite
    /// Mirror of WOZ INFO byte +2 (`write_protected`). Folded into
    /// `isWriteProtected()` so the per-file flag survives once the WOZ
    /// blanket gate is lifted. Stays false for non-WOZ formats.
    bool fileWriteProtected = false;
    bool hostReadOnly_      = false;   // the notch — see setHostWriteProtected
    std::string integrityWarning_;     // see integrityWarning()
    uint16_t wozCompatibleHardware_ = 0;   // WOZ INFO +40, 0 = unknown
    uint16_t wozRequiredRamK_       = 0;   // WOZ INFO +42, 0 = unknown
    pom2::MediaFileStamp fileStamp_;   // the file as this mount read it
    pom2::MountedMediaFileHold mountHold_;   // `path` is in use (MediaAutosave.h)
    /// WOZ INFO byte +39 — `optimal_bit_timing`. Measured in 125 ns units.
    /// 32 = 4 µs (the standard 5.25" Apple II cell duration; default for
    /// any WOZ1 image, since INFO version 1 didn't carry the field, and
    /// WOZ2 too unless the imager set otherwise). The flux-event view
    /// scales `i * lssCyclesPerCell + lssCyclesPerCell/2` by this so a
    /// disk mastered at e.g. 28 (3.5 µs) or 40 (5 µs) plays back at the
    /// rate Applesauce captured. LSS clock is nominally 2 MHz → 1 LSS cycle
    /// = 500 ns (really half a bus cycle, 488.9 ns NTSC — a convention for
    /// BIT tracks only, see DiskImage.cpp above `lssCyclesPerCell`; FLUX
    /// tracks convert exactly) → `lssCyclesPerCell = optimalBitTiming / 4` (integer when
    /// the imager picked a multiple of 4, which is the universal case
    /// in practice). 0 means "field not present, assume default 32".
    /// [D] MAME as_dsk.cpp @ mame0289 does NOT read it: woz_format::load
    /// reads INFO +0, +1, +46 and +48 only, and spreads every track over
    /// 200 ms (WozBitTiming.h).
    uint8_t optimalBitTiming = 32;
    std::string path;
    std::string lastError;
    bool writeBackEnabled = pom2::mediaWritableByDefault();   // see MediaWritePolicy.h
    bool anyDirty = false;
    bool detachedSession_ = false; // guest writes stay in RAM, never a host-file target

    pom2::MediaAutosave autosave_;
    uint64_t lineage_ = 0;   // this mount, for commit ordering; 0 = unnamed

    // Fixed count, heap-backed; deep copy and constant-time buffer moves.
    // Only construction sizes this vector; loaders preserve kTracks.
    std::vector<TrackBuffer> tracks;
    std::array<bool, kTracks>        dirty{};

    // ── Write framing (see writeFlux; a WOZ's use of it: writeWozBits) ──
    // A nibble store has no notion of angular length, so the flux the head
    // lays down has to be FRAMED back into nibbles the way the read LSS
    // frames it: skip 0-cells until a 1, then that 1 plus the next seven
    // cells are one nibble. The framing is continuous across the ~30-
    // transition chunks DiskIICard flushes in — a nibble routinely straddles
    // two flushes — so the shift accumulator and the destination slot live
    // here, per track, and are re-anchored only when a window arrives that
    // isn't contiguous with the previous one (a new write burst).
    struct WriteFraming {
        int64_t nextCycle = INT64_MIN;   // end of the last spliced window
        int     nibbleIdx = -1;          // buffer slot the next nibble lands in
        uint8_t acc       = 0;           // shift accumulator
        int     accBits   = 0;           // 0 = waiting for the leading 1 bit
        int64_t origin    = 0;           // LSS cycle the burst's cell grid starts at
        int     nextCell  = -1;          // first cell this burst hasn't framed
        // A window may end mid-cell, so that cell's remaining span (and any
        // transition in it) belongs to the NEXT flush. Hold its bit back
        // rather than framing half a cell twice.
        bool    heldValid = false;
        bool    heldBit   = false;
        int     heldCell  = -1;
        // The unbroken stretch of writing this burst belongs to, for a .nib
        // (cutToOneTurn). Not in a session: one saved in mid-format needs the
        // formatter's next pass over that track.
        int     turnStart = -1;          // slot it began in
        int64_t turnBegan = 0;           // LSS cycle (the byte gate: its last slot)
        int     turnSlots = 0;           // the byte gate's count
    };
    std::array<WriteFraming, kTracks> writeFraming{};

    // Lazy per-quarter-track bit-cell expansion cache. Populated on
    // first `bitAt`/`trackBitLength` call; invalidated by `writeNibbleAt`
    // / `eject` / new `loadFile`. For non-WOZ formats only the slots at
    // `qt % 4 == 0` are populated (mirroring whole-track data); WOZ may
    // populate any slot where TMAP[qt] != 0xFF. Mutable so that const
    // `bitAt` can fill the cache on demand.
    mutable std::array<std::vector<uint8_t>, kQuarterTracks> bitStream;
    mutable std::array<bool, kQuarterTracks>                 bitStreamValid{};
    mutable std::array<int, kQuarterTracks / 4 + 1> nibSlots_{};   // nibTrackNibbles, 0 = ask
    int  nibTrackNibbles(int track) const;
    /// A .nib's track after a guest wrote a whole turn without stopping: what
    /// it wrote, from `start` up to `end`, and nothing else. The file has 6656
    /// slots, more than 200 ms holds; the ones left over are $00. Returns the
    /// slot the head is at then.
    int  cutToOneTurn(int track, int start, int end);

    // ── WOZ write-back state ────────────────────────────────────────────
    // The entire WOZ file is snapshotted into `wozRaw` at load time so
    // saveDirty() can splice modified bit-cell streams back into their
    // original chunk slots. Each populated quarter-track gets a stable
    // (byteOff, byteLen, bitCount) triple pointing at the matching TRKS
    // sub-chunk; writeFlux only updates `bitStream[qt]`, and saveDirty
    // walks the dirty bits to re-pack into `wozRaw` before writing.
    //
    // The CRC32 header bytes are zero in `wozRaw` after the first capture
    // and are recomputed at commit time, off the lock, over the payload that
    // reaches the file (`PendingWriteBack::wozCrc`). They used to be left at
    // zero — the "not computed" sentinel the WOZ reference allows — which
    // was legal and threw away the file's only integrity check the first
    // time the guest wrote to it.
    std::vector<uint8_t> wozRaw;
    std::array<size_t, kQuarterTracks> wozQtByteOff  {};
    std::array<size_t, kQuarterTracks> wozQtByteLen  {};
    std::array<size_t, kQuarterTracks> wozQtBitCount {};
    std::array<bool,   kQuarterTracks> wozQtDirty    {};
    // WOZ 2.1 FLUX keeps original 125 ns positions outside write windows.
    // These are the surface; fluxStream / bitStream of such a quarter track
    // are its projection onto LSS cycles (`projectFluxTrack`).
    //
    // ── Flux ticks and LSS cycles ────────────────────────────────────────
    // [B] WOZ 2.1 reference, FLUX/TRKS: a flux stream counts 125 ns ticks.
    // [B] Sather, Understanding the Apple II ch. 9: the sequencer is clocked
    //     at twice the CPU rate (Q3), so an LSS cycle is half a bus cycle —
    //     488.9 ns at 1 022 727 Hz (NTSC), 492.3 ns at 1 015 625 Hz (PAL),
    //     not 500. One LSS cycle is therefore 176/45 = 3.911 ticks (NTSC) or
    //     256/65 = 3.938 (PAL), not 4.
    // [D] Casso `Disk2NibbleEngine.h:135-143` @ 2d899adf converts the same
    //     way (176/45 ticks per sequencer clock, revolution = tick sum).
    //     MAME `as_dsk.cpp:81-101` @ mame0289 instead stretches every flux
    //     track to exactly 200 ms.
    // POM2 divided by a flat 4 until 2026-11-06, which played every flux
    // track 2.27 % fast (1.56 % on a PAL machine): a cell an Apple II wrote
    // — 4 bus cycles, 31.3 ticks — came back as 7.82 LSS cycles where the
    // same cell on a BIT track is 8.
    //
    // Rounding: a transition belongs to the LSS cycle it happens IN (floor),
    // a revolution lasts until its last tick is over (ceil), and a cycle
    // starts at the first tick that belongs to it (ceil). So every tick of
    // the surface has a cycle inside the revolution, a position the LSS
    // wrote reads back on the cycle it was written at, and a write window
    // [a, b) of cycles covers exactly the ticks that project into it.
    int fluxBusHz_ = kNtscBusHz;
    bool speedDrift_ = true;
    int64_t fluxTicksToLss(int64_t ticks) const {
        return ticks * fluxBusHz_ / 4000000;
    }
    int64_t fluxPeriodToLss(int64_t periodTicks) const {
        return pom2::wozlimits::fluxPeriodToLss(periodTicks, fluxBusHz_);
    }
    int64_t lssToFluxTicks(int64_t lss) const {
        return (lss * 4000000 + fluxBusHz_ - 1) / fluxBusHz_;
    }
    /// fluxStream / bitStream / period of one FLUX quarter track, from its
    /// ticks. `slot` must have `wozQtFluxPeriodTicks[slot] != 0`.
    void projectFluxTrack(int slot) const;
    std::array<std::vector<int>, kQuarterTracks> wozQtFluxTicks{};
    std::array<int, kQuarterTracks> wozQtFluxPeriodTicks{};
    std::array<size_t, kQuarterTracks> wozQtFluxHeaderOff{};
    // DiskImageWozFlux.cpp: a MacBinary envelope follows a payload that grew.
    static void refitMacBinaryEnvelope(std::vector<uint8_t>& header,
                                       std::vector<uint8_t>& trailer, std::size_t payload);
    void writeWozFlux(int qt, int64_t start, int64_t end, int count,
                      const int64_t* transitions, int64_t revolutionStart);
    /// writeFlux on a WOZ bit-cell track (DiskImageWozFlux.cpp): one cell per
    /// 4 us of the write's clock, the last revolution of a longer window.
    void writeWozBits(int qt, int64_t start, int64_t end, int count,
                      const int64_t* transitions, int64_t revolutionStart);
    bool applyWozFluxWriteBack();
    bool growWozFluxSlot(int qt, size_t bytesNeeded);
    // A write to a quarter-track the WOZ does not carry (TMAP $FF): add a
    // TRKS slot to `wozRaw`, point TMAP at it and seed a blank bit stream.
    bool allocateWozTrack(int qt);
    bool growWozForTrack(int qt);
    // One log line per quarter-track whose allocation failed, not one per
    // ~30-transition flush.
    std::array<bool, kQuarterTracks> wozAllocFailed_{};
    void expandTrackBits(int qt) const;

    // Lazy per-quarter-track flux event cache (sorted ascending, in
    // [0, period)). Mirrors MAME's m_image flux-event vector but stored
    // in LSS cycles rather than 200M-position units.
    mutable std::array<std::vector<int>, kQuarterTracks> fluxStream;
    mutable std::array<bool, kQuarterTracks>             fluxStreamValid{};
    /// True revolution period (LSS cycles) for quarter-tracks populated
    /// from a WOZ FLUX delta stream; 0 everywhere else. A flux capture's
    /// period is the SUM of its tick deltas, converted by `fluxTicksToLss`
    /// ([D] MAME `as_dsk.cpp:81-102` @ mame0289 accumulates the same stream into
    /// the track's total time, then rescales it — see fluxBusHz_) — it is
    /// NOT `bit_count × optimal_bit_timing`, so `trackPeriod` must
    /// return this instead of the synthetic-bitstream-derived product
    /// or every revolution wraps short/long and the flux timeline
    /// desynchronises a little more per revolution.
    mutable std::array<int, kQuarterTracks>              fluxQtPeriodLss{};
    void expandTrackFlux(int qt) const;

    // ── Search cursor for getNextTransition (performance only) ───────────
    // The binary search inside getNextTransition was ~20 % of a disk-active
    // profile (callgrind on `pom2_bench --disk … --frames 1200`): a track
    // holds tens of thousands of flux events, so every call paid ~16 probes
    // — while the LSS actually walks the revolution STRICTLY SEQUENTIALLY
    // and lands on the same index, or the very next one, nearly every time.
    //
    // These two members remember the previous answer. They are a HINT, never
    // an authority: the fast path re-verifies that the remembered index still
    // *is* the lower bound (two comparisons) before using it, so a stale hint
    // — a write splice that rebuilt the flux array, a track step, an eject,
    // a snapshot restore — simply fails verification and falls back to the
    // full search. Nothing has to invalidate them, and that is the point: an
    // invalidation you can forget to place at one of its sites is a
    // correctness bug waiting to happen, a self-verifying hint cannot be.
    //
    // `mutable` because getNextTransition is const and this changes nothing
    // observable. Not thread-safe and doesn't need to be: the flux read path
    // runs on the CPU worker thread only (DiskIICard::lssSync,
    // IWMDevice::sync), both under `stateMutex`.
    mutable int    lbHintQt_  = -1;
    mutable size_t lbHintIdx_ = 0;
    /// LSS cycles per bit cell, derived from `optimalBitTiming`. Default
    /// 8 (= 4 µs / 0.5 µs per LSS cycle). WOZ2 honours INFO+39; WOZ1 and
    /// non-WOZ formats keep the default. Used by `expandTrackFlux` and
    /// `trackPeriod`.
    int lssCyclesPerCell() const;
    /// The cell width in QUARTER LSS cycles — `optimal_bit_timing` itself,
    /// since its unit (125 ns) is a quarter of the 500 ns LSS cycle. 32 for
    /// every image but a WOZ2 that says otherwise; Prisoner 2's needs 33
    /// (8.25 cycles), which `lssCyclesPerCell()` truncates to 8. The cell
    /// grid below is built on this, so a non-multiple of 4 is honoured
    /// while 32 gives the exact integers it always gave.
    int cellQuarters() const { return optimalBitTiming >= 4 ? optimalBitTiming : 32; }
    /// The cell an LSS cycle falls in: floor(lss × 4 / quarters).
    int64_t cellAtLss(int64_t lss) const { return lss * 4 / cellQuarters(); }
    /// The first LSS cycle of cell `cell` — ceil(cell × quarters / 4), the
    /// exact inverse of cellAtLss (a floor here would hand cycle 8 of a
    /// 33-quarter grid to cell 1 while cellAtLss puts it in cell 0).
    int64_t cellStartLss(int64_t cell) const { return (cell * cellQuarters() + 3) / 4; }

    /// Aliasing function: maps an externally-supplied quarter-track index
    /// to the actual storage slot. Non-WOZ formats only carry whole-track
    /// data, so every qt aliases to its `wholeTrackOf` slot. WOZ formats
    /// keep distinct streams per quarter-track and pass the index through.
    int qtSlot(int qt) const {
        return wozFormat ? qt
                         : std::min(wholeTrackOf(qt) * 4, kQuarterTracks - 4);
    }

    void invalidateBitStream(int slot) {
        bitStreamValid[slot]  = false;
        nibSlots_[static_cast<std::size_t>(slot / 4)] = 0;
        fluxStreamValid[slot] = false;
        bitStream[slot].clear();
        fluxStream[slot].clear();
    }
    void invalidateWholeTrack(int wholeTrack) {
        // For non-WOZ writes (writeNibbleAt / writeFlux), only the slot
        // at qt = wholeTrack*4 has cached data; the others alias to it.
        invalidateBitStream(wholeTrack * 4);
    }
    void invalidateAllBitStreams() {
        bitStreamValid.fill(false);
        nibSlots_.fill(0);
        fluxStreamValid.fill(false);
        for (auto& bs : bitStream)  bs.clear();
        for (auto& fs : fluxStream) fs.clear();
        fluxQtPeriodLss.fill(0);
    }

    void nibblizeTrack(int track, const uint8_t* sectors, uint8_t volume,
                       const int* logicalForPhysical);
    static void writeAddressField(uint8_t*& dst, uint8_t volume,
                                  uint8_t track, uint8_t sector);
    static void writeDataField   (uint8_t*& dst, const uint8_t* src);

    // 13-sector (5-and-3) counterparts — verbatim port of [D] MAME
    // `ap2_dsk.cpp:306-382 @ mame0289` a2_13sect_format. Address prologue D5 AA B5
    // (vs D5 AA 96), data field 5-and-3 (411 nibbles vs 6-and-2 343).
    void nibblizeTrack13(int track, const uint8_t* sectors, uint8_t volume);
    static void writeAddressField13(uint8_t*& dst, uint8_t volume,
                                    uint8_t track, uint8_t sector);
    static void writeDataField13   (uint8_t*& dst, const uint8_t* src);

    /// Result of the content-driven format detector. `payloadOff` and
    /// `payloadLen` describe the slice of the input buffer that the
    /// matching per-format loader should consume — e.g. for a 2MG-wrapped
    /// image these skip the 64-byte header. For plain `.dsk`/`.po`/`.nib`
    /// the payload is the whole file. `order` and `volume` carry the
    /// decoded sector skew + volume number when applicable.
    struct DetectResult {
        ImageKind   kind          = ImageKind::Unknown;
        std::size_t payloadOff    = 0;
        std::size_t payloadLen    = 0;
        SectorOrder order         = SectorOrder::Dos33;
        uint8_t     volumeNumber  = 254;
        bool        writeProtect  = false;  // 2IMG flags bit 31 (locked)
        // Set when the source is wrapped in a 2IMG / .2mg envelope.
        // `twoImgHeaderEnd` is the offset of the first payload byte —
        // every byte before it is part of the header (which includes
        // the 64-byte fixed prefix plus any inline comment/creator
        // chunks); `twoImgTrailerStart` is the offset just past the
        // payload, where trailing comment/creator chunks (if any) live.
        // The loader copies [0, twoImgHeaderEnd) and
        // [twoImgTrailerStart, file end) into `twoImgHeaderRaw` and
        // `twoImgTrailerRaw` so a future write-back can re-emit them
        // byte-for-byte around the modified payload.
        bool        twoImgWrap         = false;
        std::size_t twoImgHeaderEnd    = 0;
        std::size_t twoImgTrailerStart = 0;
        std::string diag;   // human-readable trace, logged on success
        std::string error;  // populated when kind == Unknown
    };

    /// Inspect the raw bytes of an image file and decide what it is.
    /// Pure — no I/O, no member mutation. The file path is only used as
    /// a hint (extension fallback when the content is ambiguous, e.g.
    /// distinguishing a 143 360-byte ProDOS-skewed image from a
    /// DOS-skewed one when the volume directory sniff returns nothing).
    static DetectResult detectFormat(const std::string& path,
                                     const std::vector<uint8_t>& bytes);

    /// Per-format buffer loaders. Each populates `tracks[]` (and any
    /// format-specific state) from the supplied byte slice, sets the
    /// appropriate `*Format` flags, and invalidates the bit-cell cache.
    /// Return false (with `lastError` filled) on internal failure.
    ///
    /// `nibblesPerTrack` controls how many source bytes are read per
    /// track. The standard `.nib` format uses 6656 (= the runtime
    /// storage width). The rarer CNib2 variant uses 6384; the loader
    /// pads each track up to 6656 with $FF (sync gap) so the rest of
    /// the controller is format-agnostic.
    bool loadNibFromBuffer(const uint8_t* data, std::size_t len,
                           int nibblesPerTrack,
                           const std::string& imgPath);
    bool loadSectorImageFromBuffer(const uint8_t* data, std::size_t len,
                                   SectorOrder order, uint8_t volume,
                                   const std::string& imgPath);

    /// WOZ1/WOZ2 parser. Follower of [D] MAME's
    /// `as_dsk.cpp:308-396 @ mame0289` `woz_format` chunk walk: looks for
    /// INFO, TMAP, TRKS in any order; accepts both ([B] WOZ 1.0 / 2.1) WOZ1 (160
    /// fixed 6656-byte slots, bit_count at offset +6648 LE u16) and WOZ2
    /// (160 × 8-byte TRK headers; data at file offset
    /// starting_block × 512 with bit_count as u32). Bits are MSB-first
    /// within each byte. Each quarter-track 0..159 sources its bit
    /// stream from its own TMAP entry, so disks that bury protection
    /// data on quarter- or half-tracks (Spiradisc, RWTS18, Locksmith
    /// Fast Copy) decode correctly.
    bool loadWozBytes(std::vector<uint8_t> bytes, const std::string& imgPath);

    /// Decode one track's nibble buffer back into 16 × 256-byte logical
    /// sectors. Returns true if any sector was successfully decoded.
    /// Sectors that can't be parsed (no prologue, bad checksum) are
    /// left untouched in `outSectors`. `decodedMask`, when given, gets one
    /// bit per sector that DID decode — the write-back refuses a track that
    /// is not all there (DiskImage_WriteBack.cpp) rather than let the
    /// missing sectors keep whatever the file held.
    static bool decodeNibbles(const TrackBuffer& buf, int expectedTrack,
                              uint8_t outSectors[kSectorsPerTrack][kSectorBytes],
                              uint32_t* decodedMask = nullptr);

    /// 13-sector (5-and-3) decoder, inverse of writeDataField13. Used by
    /// saveDirty for .d13/.dsk write-back. outSectors indexed by the
    /// address-field sector number (0..12). `blankAsZeros`, for a save only:
    /// a sector formatted and never written decodes to zeros. A reader (the
    /// catalog) must still hear that it holds nothing.
    static bool decodeNibbles13(const TrackBuffer& buf, int expectedTrack,
                                uint8_t outSectors[kSectorsPerTrack13][kSectorBytes],
                                uint32_t* decodedMask = nullptr, bool rdosMarks = false,
                                bool blankAsZeros = false);
};

/// Classify `path` for slot routing by file extension + size (a `.2mg` by its
/// header's payload, a `.woz` by its INFO disk type). The Disk Library's scan
/// calls it for every file (DiskLibrary_ImGui::rescanInto), so the UI and the
/// CLI launcher route identically. Returns `Unknown` if the file is missing or unrecognised.
DiskSlotClass classifyDiskForSlot(const std::string& path);

#endif // POM2_DISK_IMAGE_H

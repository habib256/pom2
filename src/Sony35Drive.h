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

// Sony35Drive — 3.5" Sony floppy drive model attached to the IWM. Port
// of [D] MAME's `applefdintf_device::add_35` device @ mame0289 (the Sony 3.5"
// 800 KB drive of the Mac 512Ke / Mac Plus / Apple //c+ / IIgs; the Mac 128K
// gets the single-sided `add_35_sd`, mac128.cpp:1186, 1241).
//
// The 3.5" drive's interface to the IWM is **fundamentally different**
// from the Disk II 5.25" drive's stepper-motor wiring:
//
//   * On 5.25", IWM phase lines φ0..φ3 are connected to four solenoids
//     that step the head one quarter-track per pulse pattern.
//
//   * On 3.5" Sony, the same four phase pins become a tiny command bus:
//     CA0, CA1, CA2(=PH2/HD), LSTRB(=PH3). The IWM also exposes SEL
//     (drive select) — together they address an 8-line "register"
//     space inside the drive.
//
//       Read register select  = { HDSEL, CA2, CA1, CA0 }  (MAME m_reg —
//       bit 3 is the head-select LINE via ssW, not the IWM drive select)
//       Write register select = same bits, latched by an LSTRB pulse
//
//     Reads come back on the SENSE line, which the IWM samples on
//     `read_register` (control = $40) reads. Writes are toggles —
//     pulsing LSTRB high with a given register address performs a
//     drive action (motor on, motor off, eject, step, direction set).
//
//     [B] Apple 699-0452-A 800K Double-Sided Drive ERS (1986) Table 1,
//     sheet 17 (page image); [D] MAME `mac_floppy_device` in
//     `src/devices/imagedev/floppy.cpp:3208-3420 @ mame0289`. The register
//     table in the .cpp lists the bits POM2 honours.
//
// Phase 1 scope (this file):
//   * `seekPhaseW(uint8_t phases)` — interprets the phase bits as a
//     read-register select OR a strobed write-register, drives the
//     internal state (motor on/off, eject, direction, head select).
//   * `senseR()` — returns the current SENSE bit for the selected
//     read register. The //c+ firmware probes the drive via this
//     register set during the cold-boot dispatch (`$C8xx` SmartPort
//     handler in bank 1) — without this, the probe reads back garbage
//     and the firmware loops indefinitely.
//   * `monW(bool enableHigh)` — /ENBL. Low starts nothing (the motor is a
//     strobed command); high presets the latches: motor off, /DIRTN zero.
//   * Disk image attach (`setImage(Disk35Image*)`).
//
// Flux side: nextTransition() (cells from the zoned GCR encoder, or a
// WOZ/MOOF capture's own cells and flux) and writeStart()/writeFlux()
// (splice, then fold decoded sectors back; a capture takes the flux).

#ifndef POM2_SONY35_DRIVE_H
#define POM2_SONY35_DRIVE_H

#include "CpuClock.h"
#include "Disk35Image.h"
#include "HeadTrail.h"
#include "Sony35Gcr.h"

#include <cstdint>
#include <memory>
#include <vector>

class FloppySoundSink;

namespace pom2 {

class Sony35Drive
{
public:
    Sony35Drive();

    /// The bit cells this drive reads off (track, head) of a GCR block image,
    /// from its blocks alone: the Disk Inspector's surface of a `.po`. Empty
    /// when the disk has no such side.
    static void synthesiseTrack(int track, int head, const sony35::GcrFormat& format,
                                const std::vector<uint8_t>& blocks, std::vector<uint8_t>& cells);

    /// Controller reset stops activity but retains the track, the step
    /// direction and the eject latch (the drive port has no RESET line). A
    /// new mechanism starts at track zero, stepping toward cylinder 1, with
    /// the eject latch low.
    void reset(bool newMechanism = false);

    /// Attach (or detach with nullptr) the Disk35Image slot the drive
    /// reads from. The slot is a stable container owned by the host;
    /// loading/ejecting media inside that container is signalled by
    /// `notifyMediaChange()` (drives the disk-change flip-flop).
    void setImage(Disk35Image* image);
    Disk35Image* image() const { return image_; }

    /// Pulse the disk-change flip-flop. Call after Disk35Image::loadFile
    /// or eject() so the //c+ firmware's "media changed" SmartPort
    /// probe latches the new state.
    void notifyMediaChange();
    /// Session media were replaced while mechanism state stayed unchanged.
    void invalidateSessionCache() const { invalidateCache(); }
    void appendSessionWriteState(std::vector<uint8_t>& out) const;
    bool loadSessionWriteState(const uint8_t* data, size_t len, bool commit = true);

    /// True iff a disk is currently inserted (slot wired AND image
    /// loaded inside it). Out-of-line to avoid pulling Disk35Image's
    /// full definition into every includer of this header.
    bool isInserted() const;

    /// IWM /ENBL notification (`enableHigh` true = the drive has just been
    /// DISABLED). Enabling starts nothing: MotorOn is a CA/LSTRB command.
    /// Disabling presets the drive's control latches: the motor stops and
    /// /DIRTN goes to zero (toward the center). [B] Apple 699-0452-A 800K
    /// Double-Sided Drive ERS (1986), sheet 18 § 3.2.2 and § 3.2.4.1, sheet
    /// 19 § 3.2.4.3 (page images). [D] MAME mac_floppy_device::mon_w
    /// (floppy.cpp:3417-3420 @ mame0289) ignores the line. The angle under the
    /// head is kept ([F] the platter coasts). See the .cpp for the //c Plus
    /// ROM evidence.
    void monW(bool enableHigh);
    /// Whether a disable presets the latches (default true). Off only for the
    /// UniDisk 3.5's private mechanism, which is not on an Apple 3.5 Drive
    /// port: its ROM strobes MotorOn only at start-up and before a transfer
    /// ([C] unidisk.bin $E61C-$E623, see UniDiskProcessor.cpp), so a preset
    /// could leave a downloaded routine with a stopped motor.
    void setEnablePresets(bool on) { enablePresets_ = on; }

    /// IWM head-select wire (m_floppy->ss_w). MIG routes this from READS
    /// of $CE40 (head 0) / $CE60 (head 1) in its bank-1 window
    /// (IIcClassProfile::migRead). Side
    /// 0 = false, side 1 = true.
    void ssW(bool side1);

    /// IWM phase bus (m_floppy->seek_phase_w). Bits 0..3 = CA0, CA1,
    /// CA2 (or PH2 / HD), LSTRB. SEL is a separate IWM control bit
    /// `m_control & 0x20` → device select 1 vs 2; we don't have it
    /// here so we feed it through `setSel`. `emuCycles` is the host's
    /// emulated CPU cycle counter at the moment the IWM strobed —
    /// forwarded to the FloppySoundSink for head-step / motor-on
    /// cadence (mirrors `DiskIICard::seekPhaseW` on the 5.25" side).
    /// `enabled` false: a drive whose /ENBL is high follows the address lines
    /// but takes no LSTRB command. [B] ERS 699-0452-A sheet 16 § 3.1: "For
    /// any communication with the drive, the /ENBL line must be low."
    void seekPhaseW(uint8_t phases, uint64_t emuCycles = 0, bool enabled = true);

    /// Inject the mechanical-sound source (head step, motor spin-up /
    /// down, disk insert / eject click). Optional — when nullptr the
    /// drive is silent. Same plumbing as `DiskIICard::setFloppySound`
    /// but per-drive so internal vs external can route to different
    /// pitch / volume profiles if needed later.
    void setFloppySound(FloppySoundSink* fs) { sound_ = fs; }

    /// Where the firmware-issued eject (register 7) sends its write-back.
    ///
    /// That register is strobed from the IWM path, i.e. on the CPU worker
    /// with `stateMutex` held — and CLAUDE.md's rule is that the lock is
    /// never held across file I/O: an 800 KB rewrite plus two fsyncs there
    /// freezes the machine and the window together, cancel button included.
    /// With a sink wired the drive captures the payload (a memcpy) and the
    /// host writes it with the lock released. Without one it saves inline,
    /// which is what a single-threaded host (CLI, tests) wants.
    void setWriteBackSink(Disk35WriteBackSink* sink) { writeBackSink_ = sink; }
    /// Who carries out a firmware eject instead of this drive: the UniDisk
    /// processor's private mechanism shares a bay's medium, and the bay's
    /// owner ejects it through its own path (flush unlocked, settings told).
    void setEjectHandler(std::function<void()> handler) { ejectHandler_ = std::move(handler); }

    /// User-facing one-shot — host calls this after a successful mount
    /// (`inserting` true) or eject so the drive emits a click via the
    /// sound sink without going through the IWM strobe path. Idempotent:
    /// nullptr sink → no-op. The MAME bank plays one click either way;
    /// the Virtual ][ bank picks the lid-close or lid-open recording.
    void emitInsertClick(bool inserting = true);

    /// IWM SEL wire — bit 5 of IWM control register. Distinguishes
    /// "external" vs "internal" drive on the //c+. It is NOT a
    /// register-select bit: bit 3 of the register address is HDSEL (ssW),
    /// see regSelect().
    void setSel(bool sel);

    /// SENSE line readout — the IWM samples this when the host reads
    /// the IWM status register (control = $40). MAME returns it via
    /// `m_floppy->wpt_r()` on the IWM read path.
    /// Returns true if SENSE is HIGH (=> IWM read-side reports WP bit
    /// SET, i.e. the high bit of the status byte is 1).
    ///
    /// `nowCycles` is the caller's emulated CPU-cycle clock, for register 3
    /// (the eject latch's 2 s) and 0xB (the tachometer) — [D] MAME reads `machine().time()` there
    /// (floppy.cpp:3293-3301 @ mame0289). Callers that do not have a clock pass 0 and
    /// get a tach stuck at the start of its cycle, which is what every
    /// register-table test wants.
    bool senseR(uint64_t nowCycles = 0) const;

private:
    /// Raw register table behind senseR() — split out so the env-gated
    /// diagnostic trace (`POM2_TRACE_IWM_SENSE=1`) can log the (reg,
    /// value) pair without duplicating the switch.
    bool senseValue(uint8_t reg, uint64_t nowCycles) const;

public:

    /// Convenience accessors for inspectors / save state.
    bool isMotorOn()        const { return motorOn_; }
    /// A firmware eject is queued on the write-back sink and not yet on disk.
    bool isEjectPending()   const { return ejectPending_; }

    /// A HOST eject is saving this medium with the machine lock released
    /// (EmulationController::eject35, phase 2). Its capture took the writes
    /// out and left the medium clean, so a guest EjectOn in that window used
    /// to find nothing to save and drop the disk on the spot — and when the
    /// host commit then failed, phase 3 found no medium to hand the writes
    /// back to. While reserved, EjectOn is HELD (remembered, not acted on);
    /// the host eject decides at phase 3: it ejects on success (the guest's
    /// request with it), or leaves the disk loaded and dirty on failure,
    /// the guest's eject refused as a sinkless EjectOn refuses one whose
    /// save failed. Call both under the machine lock. Transient: not part of
    /// the session record.
    void reserveHostEject() { hostEjectReserved_ = true; guestEjectHeld_ = false; }
    /// End the reservation; true when the guest strobed EjectOn meanwhile.
    bool releaseHostEject()
    {
        const bool held = guestEjectHeld_;
        hostEjectReserved_ = false;
        guestEjectHeld_    = false;
        return held;
    }
    bool hostEjectReserved() const { return hostEjectReserved_; }

    /// Guest-write diagnostics. `sectorsDecoded` counts sectors the decoder
    /// ACCEPTED out of the cells this drive wrote — right track, right side,
    /// address checksum, data checksum and the DE AA epilogue all valid.
    /// `sectorsCommitted` counts the subset that actually changed a block.
    ///
    /// They are deliberately two numbers, because they answer two different
    /// questions and only the first one is about the emulator. A guest that
    /// rewrites a sector with the bytes already on the disk has written
    /// correctly and changed nothing — which is exactly what ProDOS 8 does
    /// while booting the //c+. `iicplus_boot35` asserted the image had gone
    /// dirty and read "the write path never ran" out of a clean image; the
    /// write path had in fact fed six complete 717-byte sectors. Measured
    /// 2026-09-12: 9 sectors accepted on track 53, 12 on tracks 0 and 2,
    /// every one identical to the medium.
    uint32_t sectorsDecoded()   const { return sectorsDecoded_; }
    uint32_t sectorsCommitted() const { return sectorsCommitted_; }
    /// Asked of the MEDIUM, never of a cache. There used to be a
    /// `writeProtect_` member refreshed only by `reset()` / `setImage()` /
    /// `notifyMediaChange()`, so every later change — the user toggling
    /// write-back on the mounted image — left it stale, and the UI snapshot
    /// (StorageCoordinator.cpp) overwrote the image's correct value with it.
    /// `writeFlux` and sense register 0x9 always asked the image directly, so
    /// the cache only ever disagreed with the drive's own behaviour.
    bool isWriteProtected() const {
        return !image_ || image_->isWriteProtected();
    }
    int  track()            const { return track_; }
    bool side1()            const { return side1_; }
    /// Where this head has been (HeadTrail.h: position = track * 2 + side),
    /// for the Disk Inspector. Host-side only, in no snapshot or session;
    /// records nothing until the inspector gives it a clock.
    HeadTrail& headTrail() { return headTrail_; }

    // ── Phase 2: flux-source side of the drive ─────────────────────────
    //
    // The IWM consults `nextTransition(fromCycle, revStart)` to find
    // the next flux event under the head. Mirrors MAME's
    // `floppy_image_device::get_next_transition` for the 3.5" Sony
    // drive. A block image's cells are generated on demand from its
    // blocks; a WOZ / MOOF capture serves its own cells and flux.
    //
    // The first call for a given (track, side) lazily builds the bit-
    // cell cache via the Sony GCR encoder (3 bytes in 4 disk bytes; [D] MAME
    // `flopimg.cpp:2019-2107` @ mame0289). Cache lifetime: cleared on
    // `setImage`, `eject`, `notifyMediaChange`, a head step or side
    // change, `setStandardClock`, and a capture's flux write.

    /// Cells per revolution for the current track's speed zone. [D] MAME
    /// `flopimg.cpp:2022 @ mame0289 cells_per_speed_zone[]`.
    int cellsPerRev() const;

    /// CPU cycles per revolution at the current zone's RPM (394 / 429 /
    /// 472 / 525 / 590 RPM for outermost to innermost). Derived from
    /// `60 × clock / RPM`, the clock being the video standard's (below).
    int64_t cyclesPerRev() const;

    /// The machine's crystal-derived CPU clock (`VideoTiming::cpuClockHz`).
    /// The RPM is real time, so a PAL machine (1 015 625 Hz) turns the
    /// platter in fewer CPU cycles than an NTSC one; the drive used the
    /// compile-time NTSC constant everywhere, 0.7 % off on both PAL profiles
    /// (TODO G5-3). The IWM needs no such retune: it counts ticks of the same
    /// crystal (seven per CPU cycle on either standard). Not the ACCELERATED
    /// clock — see SlotPeripheral::setStandardClock.
    void   setStandardClock(double hz);
    double standardClockHz() const { return standardClockHz_; }

    /// The same period in IWM ticks (`POM2_IWM_TICKS_PER_CPU_CYCLE`), which
    /// is the unit the flux timeline below speaks. A cell is ~14.2 ticks
    /// here against ~2.02 CPU cycles; the whole reason for the finer unit is
    /// that a window edge has to be placeable inside a cell. See CpuClock.h.
    int64_t ticksPerRev() const;

    /// IWM tick of the next flux transition strictly after `fromTick`.
    /// `revStartTick` anchors the head position (zero = cell 0 was under the
    /// head at tick 0). Returns `INT64_MAX` if the motor is stopped, no disk
    /// is inserted or the track is unformatted (no transitions).
    ///
    /// Ticks, not CPU cycles: at CPU-cycle resolution consecutive Sony cells
    /// land 2 or 3 cycles apart (they are 2.02 apart) and the IWM's walker
    /// cannot hold alignment through a 700-byte data field — measured at ~4
    /// address fields per revolution and zero sectors. Pinned by
    /// `sony35_iwm_read_path` (its IWM half has run by default since
    /// 2026-09-01; `POM2_GCR_CONTROL_ONLY=1` skips it).
    int64_t nextTransition(int64_t fromTick, int64_t revStartTick) const;

    /// The revolution anchor: the CPU cycle (the controller's clock,
    /// IWMDevice::emuCycles) at which cell 0 of the track under the head was
    /// under it. A property of THIS spinning disk, not of the controller's
    /// view of it: a disk keeps turning while its motor is on, whichever
    /// drive the IWM is looking at. Taken when the spindle starts (MotorOn
    /// from off, at the strobe's cycle, unless the disk is still coasting
    /// from a disable); dropped by MotorOff, a reset and a medium change; kept
    /// across a disable (monW: the platter coasts, [F]) and a head step,
    /// re-based when the step
    /// changes the speed zone so the ANGLE stays continuous. A drive with no
    /// anchor (never spun up through MotorOn since its medium arrived, or a
    /// restored mechanism from a build that did not save one) adopts
    /// `seedCycle` the first time it is asked — the IWM passes the cycle it
    /// attached the drive at, which is what every read used before.
    /// [D] MAME floppy.cpp:809-839 @ mame0289 (`mon_w`, off -> on:
    /// `m_revolution_start_time = machine().time()`; on -> off: never) and
    /// :651 (load with the motor on).
    int64_t revolutionAnchor(int64_t seedCycle) const;
    bool hasRevolutionAnchor() const { return revAnchor_ != kNoAnchor; }

    /// Drop the cached bit-cell stream. Called on media swap / head
    /// step so the next access rebuilds.
    void invalidateCache() const;

    /// **TEST-ONLY** dump of the raw bit-cell stream for the current
    /// (track, side) — one byte per cell, value 0 or 1. Returns an
    /// empty vector when no disk is inserted. Used by
    /// `smartport_35_smoke_test.cpp` to validate the Sony GCR encoder
    /// output against MAME's reference layout. The production code
    /// path never touches this; the IWM walker queries
    /// `nextTransition()` instead.
    std::vector<uint8_t> debugCellStream() const;

    // ── Snapshot / rewind ──────────────────────────────────────────────
    //
    // The MECHANISM state only: head track, side, motor, SEL/phase
    // latches, the step direction, the disk-change latch, the WP sense,
    // the sound-cadence stamp and the revolution anchor (an optional tail of the v1 record). Everything else on the drive either derives
    // (the bit-cell cache — `loadSnapshotState` invalidates it) or is a
    // host wiring pointer (`image_`, `sound_`, `writeBackSink_`).
    //
    // Why it has to travel: `IWMDevice` already restores its own state
    // machine, so a rewind put the controller back where it was while the
    // drive kept the head, side and motor of the ABANDONED future — the
    // walker then read cells from the wrong track and the //c+ / Liron 3.5"
    // reported I/O ERROR until the next recalibrate.
    //
    // The MEDIA is deliberately NOT captured here (an 800 K image per
    // rewind frame). The controller clears the rewind ring on a 3.5" write
    // instead, so a rewind can never cross one — see
    // `EmulationController::noteMediaWrite`.
    ///
    /// The revolution anchor is an optional 8-byte TAIL (see the .cpp), written
    /// only while a disk is in the drive and turning or coasting (it has an
    /// anchor: MotorOff drops it, a disable keeps it) — an empty drive's angle
    /// is dead state, dropped by the next medium change — and only when
    /// `withAngle`. A host whose record v1.3.0 re-captures and compares byte
    /// for byte (the Liron's session check) passes false where the angle is
    /// not its own to keep (LironCard::appendSnapshotState).
    void appendSnapshotState(std::vector<uint8_t>& out, bool withAngle = true) const;
    /// commit=false validates without clearing caches or the open write arc.
    bool loadSnapshotState(const uint8_t* data, std::size_t len, bool commit = true);

private:
    /// Drop the medium and ring the mechanism — the tail of a firmware
    /// eject, once the write-back is known to be on disk.
    void completeEject();
    /// Hand a firmware eject's capture to the sink and hold the medium until
    /// it reports; a capture taken after it (a late guest write) is queued
    /// again, never committed from the completion (no file I/O under the lock).
    void queueEjectWriteBack(Disk35Image::PendingWriteBack&& pending);

    static constexpr int64_t kNoAnchor = INT64_MIN;
    /// revolutionAnchor(); mutable because the first read adopts the seed.
    mutable int64_t revAnchor_  = kNoAnchor;
    /// Keep the angle continuous across a step from `fromTrack` (the head is
    /// on `track_` now) at CPU cycle `now`.
    void rebaseAnchorForStep(int fromTrack, uint64_t now);

    Disk35Image* image_         = nullptr;
    bool         enablePresets_ = true;   // see setEnablePresets
    bool         motorOn_       = false;
    bool         side1_         = false;
    bool         sel_           = false;
    bool         directionIn_   = false;  // true → step toward track 0
                                          // ([D] MAME floppy.cpp:290 @ mame0289 m_dir(0))
    /// When EjectOn was strobed, while the EJECT latch may still be high
    /// (sense register 3, Sony35Drive.cpp). kNoAnchor: the latch is low.
    int64_t      ejectAt_       = kNoAnchor;
    bool         ejectLatch(uint64_t nowCycles) const;
    /// Flag bit 5 of the snapshot record, which v1.3.3 read as its
    /// disk-switched sense: kept as that build kept it, and read by nothing
    /// else, so records still pass both ways byte for byte.
    bool         dskchg_        = false;
    int          track_         = 0;
    uint8_t      phases_        = 0;
    uint8_t      prevPhases_    = 0;

    /// Optional mechanical-sound sink. Non-owning. Set by
    /// EmulationController at construction time.
    FloppySoundSink* sound_     = nullptr;
    /// See setStandardClock. NTSC until told otherwise.
    double       standardClockHz_ = POM2_CPU_CLOCK_HZ;
    int64_t      cyclesPerRevZone_[5] = { 0, 0, 0, 0, 0 };
    /// Optional deferred-write-back sink (see setWriteBackSink). Non-owning.
    Disk35WriteBackSink* writeBackSink_ = nullptr;
    std::function<void()> ejectHandler_;
    /// A firmware eject whose payload is queued but not yet on disk. The
    /// medium stays in the bay until the sink reports: `submit()` returning
    /// means "queued", not "saved", and the pre-sink code ejected on the spot
    /// — a failed commit then logged a line about a disk that no longer
    /// existed, with the session's writes gone. Further EjectOn strobes are
    /// ignored while it is set (the payload is already captured).
    bool         ejectPending_  = false;
    /// See reserveHostEject.
    bool         hostEjectReserved_ = false;
    bool         guestEjectHeld_    = false;
    /// Liveness token for that deferred completion. The callback runs on the
    /// write-back thread under the machine lock, and a slot rebuild can have
    /// destroyed the drive (a Liron's bays) in between; the token dies with
    /// the drive, and destruction happens under the same lock, so an expired
    /// weak_ptr is a reliable "do not touch `this`".
    std::shared_ptr<int> aliveToken_ = std::make_shared<int>(0);
    /// Emulated CPU cycle of the last IWM strobe — used to stamp
    /// sound_->step() and sound_->motor() calls so cadence is measured
    /// in emulated time (matches the FloppySoundDevice's `emuCycles`
    /// expectation; see FloppySoundSink::step).
    uint64_t     lastStrobeCycle_ = 0;
    HeadTrail    headTrail_;
    /// The trail's position and medium for the head as it stands.
    int      trailPos() const { return track_ * 2 + (side1_ ? 1 : 0); }
    uint64_t trailMedia() const { return image_ && image_->isLoaded() ? image_->mountId() : 0; }

    /// 4-bit register address: { HDSEL, CA2, CA1, CA0 } — MAME
    /// `mac_floppy_device`: `(phases & 7) | (m_actual_ss ? 8 : 0)`.
    /// Read addresses are the same bit pattern as writes but sampled in
    /// real time.
    uint8_t regSelect() const;

    /// Strobe a write-register address (called on LSTRB rising edge).
    void strobeWriteRegister(uint8_t reg);

    // Phase 2 bit-cell cache. Populated lazily by `ensureCache()` for
    // the current (track_, side1_) tuple; `invalidateCache()` clears
    // it on media swap / head step.
    //
    // `cells_` is the source of truth — one byte per cell, value 0/1.
    // `transitionCells_` is a sorted index list derived from cells_,
    // kept in sync for the IWM walker's O(log n) `nextTransition`
    // binary search. Phase 4 write-back mutates `cells_` then
    // rebuilds the list.
    mutable int cachedTrack_ = -1;
    mutable int cachedHead_  = -1;
    mutable std::vector<uint8_t> cells_;          // 1 byte per cell
    mutable std::vector<int>     transitionCells_;
    mutable int cachedCellsPerRev_ = 0;
    mutable int64_t cachedCyclesPerRev_ = 0;

    void ensureCache() const;
    void ensureCacheFor(int track, int head) const;
    int64_t cyclesPerRevFor(int track, int head) const;
    void rebuildTransitionsFromCells() const;

    // ── Write destination, latched at write start (MAME parity) ──────────
    // [D] MAME's `floppy_image_device::write_start` (floppy.cpp:1261-1279 @ 7870bf4b4a) latches
    // `m_write_cyl` / `m_write_ss` when the controller enters write mode, and
    // `write_do_flush` commits to THAT pair (floppy.cpp:1345 @ 7870bf4b4a). POM2's phase
    // strobes reach `seekPhaseW` without flushing the IWM, so a step or a side
    // flip between the last written flux and the flush applied the bit stream
    // to whatever track the head had reached by then.
    bool writeVoid_ = false;    // this arc started on no disk or a stopped one, or the disk left during it
    bool writeActive_ = false;
    // `decodeAndCommit` is const (it is reachable from the const read path),
    // so the diagnostic counters are mutable.
    mutable uint32_t sectorsDecoded_   = 0;
    mutable uint32_t sectorsCommitted_ = 0;
    int  writeTrack_  = 0;
    int  writeHead_   = 0;
    /// The revolution anchor the write was aimed with, in IWM ticks (or
    /// INT64_MIN: take the first flush's). Latched with the track and the
    /// side: a MotorOff or a zone-crossing step re-bases `revAnchor_`, and
    /// the bits a window already holds must land where they were aimed.
    int64_t writeAnchorTick_ = INT64_MIN;
    /// Where the write head sits in the cell array, and the tick that
    /// position stands for. `IWMDevice::flushWrite` chops one continuous
    /// write into windows (`fluxWriteStart_ = when`), and the controller's
    /// bit period is NOT the medium's cell period — so re-deriving the cell
    /// from the window's start tick on every flush would make consecutive
    /// windows overlap. A cursor keeps the arc continuous.
    int64_t writeCursorTick_ = INT64_MIN;
    int     writeCursorCell_ = 0;
    /// The start of that arc and the bits laid since: a write of a whole turn
    /// sets the track's cell count, whatever windows it reached us in.
    int64_t writeArcTick_ = 0;
    int64_t writeArcBits_ = 0;
    bool    writeArcWhole_ = false;   ///< the turn was reached, the count set

public:
    // ── Phase 4: flux write-back ───────────────────────────────────────
    //
    // The IWM hands us a window of flux events recorded while it was
    // in MODE_WRITE on this drive (MAME `iwm_device::flush_write`,
    // POM2 `IWMDevice::flushWrite`). We splice the new transitions
    // into the cached cell stream — overwriting whatever the encoder
    // produced from the image — then run a GCR decoder over the
    // current cells to recover any complete sectors and push their
    // payload back into the attached `Disk35Image`. Port of [D] MAME
    // `extract_sectors_from_track_mac_gcr6` (flopimg.cpp:2109-2239 @ mame0289).
    //
    // `startTick` / `endTick` bracket the window the IWM was writing for;
    // `fluxes` is the sorted list of flux-transition timestamps inside it.
    // `revStartTick` is the same anchor `nextTransition` reads against. All
    // in IWM ticks, like the read side — the two have to share one timeline
    // or a write lands on a different cell than the read that verifies it.
    //
    // `bitPeriodTicks` is the controller's OWN bit period (IWM
    // `2 × half_window_size()`, [D] MAME iwm.cpp:335-347 @ mame0289: 14 / 16 / 28 / 32 ticks).
    // It is not the medium's cell period (14.17 ticks on the outer zone) and
    // must not be confused with it: quantising each flux stamp onto the
    // encoder's cell grid collided two consecutive bits into one cell every
    // ~84 bits and deleted 1.2 % of everything ever written. Bits are laid
    // into CONSECUTIVE cells instead, which is what a real head does.
    /// Latch the write destination. Called from `IWMDevice::writeClockStart`,
    /// mirroring MAME `iwm_device::write_clock_start` → `m_floppy->
    /// write_start()` (iwm.cpp:336-344 @ c690a9ed43).
    void writeStart();

    void writeFlux(int64_t startTick,
                   int64_t endTick,
                   const int64_t* fluxes,
                   int            count,
                   int64_t        revStartTick,
                   int64_t        bitPeriodTicks);

private:
    /// Decode `cells_` (which holds the `(track, head)` stream) for any
    /// complete sectors and write changed blocks to the attached image.
    /// Called after each writeFlux splice. Returns the number of sectors that
    /// actually got written back.
    ///
    /// `head` is the side the write was LATCHED on (`writeStart`), and it
    /// filters the decode the way `track` does: a sector whose address field
    /// names the other side of the platter was not written by this head and
    /// must not be committed to that side's blocks.
    int decodeAndCommit(int track, int head) const;
};

}  // namespace pom2

#endif // POM2_SONY35_DRIVE_H

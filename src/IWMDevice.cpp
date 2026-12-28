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

// Port of [D] MAME `src/devices/machine/iwm.cpp` @ mame0289 (`iwm_device`).
// Line refs throughout point back at the MAME source so future
// updates can be diff-checked against MAME `src/devices/machine/iwm.cpp`
// at the revision each citation names; a bare "MAME line" is mame0289
// too (DEV § IWM; docs/audits/parite-iwm-2026-11-01.md).
//
// Adaptations from MAME:
//   * `attotime` / `machine().time()` → POM2's CPU cycle counter
//     (`uint64_t`, advanced by the caller via `tick(nowCycles)`).
//   * `emu_timer` → POM2 has no timer subsystem, so the 1-emu-second
//     drive-disable delay ([D] MAME `iwm.cpp:83-97 @ mame0289 update_timer_tick`)
//     runs inline from `sync()` when the recorded `delayDeadline_`
//     is reached. EmulationController pulses `tick()` every video
//     frame so the deadline still fires when no $C0Ex traffic
//     arrives between operations.
//   * `floppy_image_device::get_next_transition(attotime)` →
//     `DiskImage::getNextTransition(qt, fromLssCycle)` for 5.25",
//     `Sony35Drive::nextTransition` for 3.5".
//   * `floppy_image_device::write_flux(start, end, count, transitions)` →
//     `DiskImage::writeFlux` / `Sony35Drive::writeFlux`.
//   * `m_devsel_cb` (host notifies drive select) → `devselCb_` fired
//     by `fireDevsel()` at MAME-faithful times: reset(0), MODE_DELAY
//     entry (1 or 2 before the timer), MODE_DELAY drain (0), and on
//     steady-state SEL transitions while active.
//   * `m_floppy->mon_w(motorOff)` → `notifyMonW(motorOff)`. For 5.25"
//     this is a no-op (DiskIICard owns motor + spin-down + audio for
//     the Disk II path). For 3.5" it fires `Sony35Drive::monW` so
//     the Sony stack's motorOn_ tracks the IWM as the master.
//
// Intentionally divergent (POM2-only):
//   * `read()` doesn't gate `control()` on `machine().side_effects_
//     disabled()` because POM2's debug surface (Memory viewer) reads
//     RAM directly and never goes through soft switches → no caller
//     needs a side-effect-free $C0Ex read today.
//   * The state machine runs in IWM ticks (7 per CPU cycle, CpuClock.h),
//     so MAME's window sizes are used unscaled (`windowSize` /
//     `halfWindowSize` / `readRegisterUpdateDelay`).
//
// Not yet ported (groundwork for a follow-up pass):
//   * `applefdintf_device::device_start/reset` base members.
//   * The Q3 fast clock MAME gives every //c-class IWM (1021800*2 Hz, [D]
//     apple2e.cpp:5320, a2iwm.cpp:42 @ mame0289; for synchronous-mode writes).
//   * Full `set_write_splice` handling — the call site fires but
//     `DiskImage::setWriteSplice` is still a stub (the WOZ1 splice point,
//     TRK +6650, is ignored).

#include "IWMDevice.h"
#include <atomic>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "CpuClock.h"
#include "Logger.h"
#include "Sony35Drive.h"

#include <algorithm>
#include <climits>
#include <cstdio>

namespace {

// [B] Apple IWM spec rev 19 p. 8 and 343-0041-A sheet 10 (page images):
// after LMotor-On clears, hold the selected enable low for 2^23 +/- 100
// FCLK with LATCH clear. The count is unspecified with LATCH set, see
// kLatchDisableDelayCycles below. [A] UncleBernie, Applefritter
// node 33721, posts #43, #46 and #74 (rev B bench). After power-up and
// reset with no intervening work he counted 8,322,817 or 8,322,818 FCLK.
// The later mode comparison gives 8,322,815. Activity can shorten the
// delay. POM2 retains the specification's nominal value in both paths.
// [D] MAME `iwm.cpp:238 @ mame0289`: 1 << 23 = 8388608 ticks of the IWM's CLOCK —
// which on //c-class machines is the 7 MHz bus clock (`A2BUS_7M_CLOCK`,
// MAME apple2e.cpp IWM instantiation), NOT the CPU clock. 8388608 / 7 M
// ≈ 1.17 s; POM2 ticks IWM time in CPU cycles, so scale by CPU/7M (= 1/7
// of the 7M tick count). The previous "1 CPU-second" constant ran the
// spin-down ~15% short (and its comment claimed the IWM clock was the
// CPU clock, which POM2's own ÷7 window scaling elsewhere contradicts).
constexpr uint64_t kDriveDisableDelayCycles =
    (8388608ull * POM2_CPU_CLOCK_HZ) / (7159090ull);

// [B] US patent 4,742,448 (Sander and Bailey), col. 6 (page image),
// gives half a millisecond with LATCH (mode bit 0) set.
// [A] UncleBernie, Applefritter comment 111007 (2025-03-10): 4,063 FCLK
// on a rev B with LATCH set, about 568 us at 7.15909 MHz. Bit 2 bypassed
// both timers. POM2 uses the patent's 500 us here. [F] Count on rev A
// and after I/O. Time /ENBL from L4 clear with modes $00/$01/$02/$03.
// [D] MAME iwm.cpp:235-239 @ mame0289 counts 2^23 in both cases.
constexpr uint64_t kLatchDisableDelayCycles = POM2_CPU_CLOCK_HZ / 2000ull;

// One platter revolution at 300 RPM (5.25") expressed in IWM ticks. The
// 3.5" zones are all faster (394-590 RPM), so this is the longest single
// revolution any drive POM2 models can have.
constexpr uint64_t kRevolutionTicks =
    (POM2_CPU_CLOCK_HZ / 5ull) * POM2_IWM_TICKS_PER_CPU_CYCLE;

// Ceiling on how much emulated time one `sync()` call may walk. The bit-cell
// walker closes the `lastSync_ → nextSync` gap one window at a time (14-32
// ticks), so the cost is linear in the gap: four revolutions is ~0.4 million
// iterations, a few milliseconds, and already far more than any legitimate
// caller asks for (`tick()` runs every video frame = 119 210 ticks NTSC, 141 960 PAL). Beyond
// that the gap is not disk time at all — it is a drive that sat MODE_IDLE for
// minutes (where `sync()` returns early and `lastSync_` stops tracking) and
// was then re-enabled, or a snapshot blob whose `lastSync_` and `now_` come
// from different machines. Left unbounded, `now_ = 0xFFFFFFFF00` against
// `lastSync_ = 0` is ~5·10¹¹ iterations *under `stateMutex`*: the machine and
// the window freeze with no way out, and a .pom2snap can put the emulator
// there (fuzz F1, reachable via the //c+ IWM section, the Liron card blob and
// the //c external port). MAME has the same walker shape and the same latent
// property; it is bounded here because POM2 can reach it from a file.
constexpr uint64_t kMaxSyncCatchUpTicks = 4ull * kRevolutionTicks;

}

namespace pom2 {

IWMDevice::IWMDevice()
{
    reset();
}

void IWMDevice::reset()
{
    // MAME `iwm.cpp:59-81 @ mame0289` device_reset.
    // [B] IWM spec rev 19 p. 5 (page image): /RESET "places all IWM outputs
    // in their inactive state" — the enable a selected Sony had goes high,
    // which presets its latches (Sony35Drive::monW). MAME's device_reset does
    // not tell the floppy; POM2 does, for the 3.5" only (notifyMonW).
    if (active_ != MODE_IDLE && !restoring_) notifyMonW(true);
    lastSync_         = now_ * POM2_IWM_TICKS_PER_CPU_CYCLE;
    nextStateChange_  = 0;
    active_           = MODE_IDLE;
    rw_               = MODE_IDLE;
    rwState_          = S_IDLE;
    // [B] Bob Bailey, IWM notes (1983-11-29), "Reading", sheet 1 (page
    // image): the read logic is not reset. Flush a byte before relying on
    // it. [A] UncleBernie, Applefritter node 33721 #12 and #41: RESET did
    // not fix the slow FCLK/2 phase on rev A or B. Zero data and read
    // shifter here give POM2 a deterministic start.
    data_             = 0x00;
    whd_              = 0xBF;
    mode_             = 0x00;
    status_           = 0x00;
    control_          = 0x00;
    wsh_              = 0x00;
    rsh_              = 0x00;
    fluxWriteStart_   = 0;
    fluxWriteCount_   = 0;
    rwBitCount_       = 0;
    phases_           = 0;
    writeDataLoaded_  = false;
    writeTail_ = 0;
    gcrFieldBytes_ = -1;
    q3ClockActive_    = false;
    syncUpdate_       = 0;
    asyncUpdate_      = 0;
    // [D] MAME `iwm.cpp:78-79 @ mame0289` fires `m_devsel_cb(0)` once during reset
    // so the host hub can drop any latched device-select state. POM2
    // mirrors via `fireDevsel(0)` (idempotent if already 0).
    fireDevsel(0);
    // The phase lines were just dropped too — tell the host hub, or a
    // Sony drive keeps acting on the pre-reset CA0-CA2/LSTRB levels.
    if (phasesCb_) phasesCb_(phases_);
}

void IWMDevice::fireDevsel(uint8_t value)
{
    if (devsel_ != value) {
        devsel_ = value;
        if (devselCb_) devselCb_(devsel_);
    }
}

void IWMDevice::notifyMonW(bool motorOff)
{
    if (sony_) {
        // For a Sony this is the drive's /ENBL: enabling starts nothing (the
        // motor is a CA/LSTRB command), disabling presets its latches
        // (Sony35Drive::monW, [B] ERS 699-0452-A § 3.2.2).
        sony_->monW(motorOff);
    }
    // 5.25" DiskImage path: DiskIICard's motor + spin-down + audio
    // wiring is the source of truth (Theme 6 audit). The IWM here is
    // a shadow on //c+ (read path authoritative when iwmAuthoritative
    // is set), so we intentionally don't propagate mon_w to the disk
    // image — DiskIICard fires its own FloppySoundSink::motor on the
    // same $C0E8/$C0E9 access that drove this controlAccess() call.
}

void IWMDevice::setFloppy(DiskImage* disk, int qt)
{
    // [D] MAME `iwm.cpp:99-115 @ mame0289 set_floppy`. When the active floppy changes
    // while the motor is enabled, MAME drops mon_w on the OLD drive
    // then raises mon_w on the NEW drive — i.e. the new drive sees the
    // motor come on as part of the rebind. POM2 mirrors this for the
    // 3.5" Sony path (DiskIICard owns 5.25" motor sound).
    if (disk_ == disk && qt_ == qt && !sony_) return;
    if (restoring_) { disk_ = disk; qt_ = qt; sony_ = nullptr; return; }
    sync(now_);
    flushWrite();
    // The 3.5" drive left behind loses its enable while one is asserted
    // (MODE_DELAY included: /ENBL stays low through the timer). [D] MAME tests
    // the motor bit (iwm.cpp:109 @ mame0289); the drive sees the line.
    if (active_ != MODE_IDLE) notifyMonW(true);
    disk_ = disk;
    qt_   = qt;
    sony_ = nullptr;                   // routing back to 5.25" path
    // No mon_w(false) here — the 5.25" Disk II path uses DiskIICard's
    // motor wiring exclusively.
}

void IWMDevice::releaseSony35()
{
    if (!sony_) return;
    if (restoring_) { sony_ = nullptr; return; }
    sync(now_);
    // The burst in flight belongs to the drive we are LEAVING — same order as
    // MAME's set_floppy, which does write_end() before rebinding.
    flushWrite();
    // The drive left behind loses its /ENBL while the IWM still drives one:
    // its latches preset (Sony35Drive::monW; [B] ERS 699-0452-A § 3.2.2).
    // MAME's `mac_floppy_device::mon_w` is a no-op, so upstream does not.
    if (active_ != MODE_IDLE) notifyMonW(true);
    sony_ = nullptr;
}

void IWMDevice::setSony35(Sony35Drive* drive)
{
    if (sony_ == drive && !disk_) return;
    if (restoring_) {
        sony_ = drive;
        disk_ = nullptr;
        if (sony_) sony_->invalidateCache();
        return;
    }
    sync(now_);
    flushWrite();
    const bool motorOn = (control_ & 0x10) != 0;
    // The outgoing drive loses its /ENBL (see releaseSony35).
    if (active_ != MODE_IDLE) notifyMonW(true);
    sony_ = drive;
    disk_ = nullptr;
    if (sony_) {
        // The SEED for a drive that has no angle yet: its cell 0 is under
        // the head at "now". A drive whose disk is already turning keeps
        // its own anchor (Sony35Drive::revolutionAnchor) — the disk does
        // not stop turning because the hub pointed the IWM elsewhere. The
        // //c Plus firmware deselects the drive after every block, and
        // re-anchoring here started every READ with cell 0 under the head:
        // 173.7 s for 1600 blocks whatever the interleave, where a turning
        // disk took 97.6 s at 4:1 and 248.0 s at 2:1 (2026-12-02; 298.1 s
        // and 259.7 s since the /ENBL preset: DEV § SmartPort 3.5" stack,
        // "Timing"). [D] MAME anchors on `mon_w` spin-up only
        // (floppy.cpp:809-839 @ mame0289).
        revStart35_ = now_;
        sony_->invalidateCache();
        if (motorOn) notifyMonW(false); // raise mon_w on new drive
        // [D] MAME iwm.cpp:114 @ mame0289 set_floppy calls update_phases after
        // rebinding. The firmware sets SENSE's address before enabling
        // the external Sony; the selected drive must see those levels.
        if (phasesCb_) phasesCb_(phases_);
    }
}

uint8_t IWMDevice::read(uint8_t offset)
{
    // [D] MAME `iwm.cpp:122-135 @ mame0289 read`. The `!machine().side_effects_disabled()`
    // guard there protects debugger peeks; POM2 doesn't expose a
    // side-effect-disabled read yet, so we always run `control()`.
    controlAccess(offset & 0xF, 0x00, /*isRead=*/true);
    // An ODD read drives nothing on the real chip ([B] IWM spec rev 19 pp. 5,
    // 7: A0 is /READ — see drivesBus). This returns the register all the same,
    // as [D] MAME iwm.cpp:122-135 @ mame0289 does, and the caller on the Apple
    // II bus answers its floating bus for it. Apple's firmware discards every
    // odd read it makes ([C] //c Plus ROM bank 1: BIT/LDA whose flags and A
    // are overwritten before use, e.g. $E50D, $E4D6, $E527 `BIT $C0ED` / BCS;
    // Liron ROM $CA0B `LDA $C087,X` / RTS, its callers load A at once). The
    // UniDisk 3.5's and the 341-0438-A card's own buses still get the
    // register: what their undriven bus reads is not modelled [F] (settled
    // by: a read of $0A01 on a UniDisk 3.5's own processor).
    switch (control_ & 0xC0) {
        case 0x00: return active_ ? data_ : 0xFF;
        case 0x40: {
            // (status & 0x7F) | wpt. [D] MAME `iwm.cpp:129 @ mame0289` reads
            // `m_floppy->wpt_r()`. For 3.5" Sony drives this is the
            // SENSE line on the currently-selected register (see
            // Sony35Drive::senseR comment block) — the //c+ firmware
            // probes /WPT, /TRACK0, /INSERTED, etc. via this same bit.
            // MAME `iwm.cpp:129 @ mame0289`:
            //   (m_status & 0x7f) | ((!m_floppy || m_floppy->wpt_r()) ? 0x80 : 0)
            // — with NO selected floppy the SENSE line reads HIGH. POM2's
            // disk_ is permanently attached by DiskIICard, so it must be
            // gated on a drive actually being enabled (devsel != 0):
            // the //c+ firmware's boot drive-scan polls status with
            // devsel=0 and waited forever on the 5.25" image's
            // write-protect bit (writable disk → 0 → $F0FF BPL loop,
            // no banner, no boot).
            bool wpt;
            const char* src;
            // `now_` goes with it: [D] MAME's mac wpt_r reads `machine().time()`
            // for the tachometer register (floppy.cpp:3293-3301 @ mame0289).
            if (sony_)      { wpt = sony_->senseR(now_);       src = "sony"; }
            else if (disk_ && devsel_ != 0)
                            { wpt = disk_->isWriteProtected(); src = "disk525"; }
            else            { wpt = true;                      src = "none"; }
            static const bool trace =
                std::getenv("POM2_TRACE_IWM_SENSE") != nullptr;
            if (trace) {
                static int lastKey = -1;
                const int key = (wpt ? 1 : 0) | (sony_ ? 2 : 0) | (disk_ ? 4 : 0);
                if (key != lastKey) {
                    std::fprintf(stderr,
                                 "[IWMST] src=%s wpt=%d control=%02X devsel=%d\n",
                                 src, wpt ? 1 : 0, control_, devsel_);
                    lastKey = key;
                }
            }
            return static_cast<uint8_t>((status_ & 0x7F) | (wpt ? 0x80 : 0x00));
        }
        case 0x80: return whd_;
        case 0xC0: return 0xFF;
    }
    return 0xFF;     // unreachable
}

void IWMDevice::write(uint8_t offset, uint8_t data)
{
    // [D] MAME `iwm.cpp:137-140 @ mame0289 write`.
    controlAccess(offset & 0xF, data);
}

void IWMDevice::flushWrite(uint64_t when)
{
    // [D] MAME `iwm.cpp:142-171 @ mame0289 flush_write`. Slice the buffered transitions
    // into the backing disk image, leaving the bit-cell write splice
    // pinned at the next event.
    if (!fluxWriteStart_) return;
    if (!when) when = lastSync_;
    if (when > fluxWriteStart_) {
        bool lastOnEdge = (fluxWriteCount_ > 0 &&
                           fluxWrite_[fluxWriteCount_ - 1] == when);
        if (lastOnEdge) --fluxWriteCount_;
        // The flux transition values in MAME live in `attotime`; POM2
        // already speaks raw cycle counts at the DiskImage boundary, so
        // we pass them through as-is.
        // 5.25" (disk_): NO flux write-back from this device — ever.
        // MAME's IWM is the only controller on its bus, but POM2 wires
        // the slot-6 DiskIICard in parallel on //c+ (Memory::memWrite
        // feeds $C0Ex to ioWriteIWM AND slots.deviceSelectWrite), and
        // DiskIICard's LSS is the 5.25" write authority everywhere else
        // in POM2. Both state machines pushing flux into the same
        // DiskImage double-wrote every 5.25" sector on the //c+ (the
        // dual-controller hazard from the 2026-07 bug hunt). The IWM's
        // write handshake state (whd_, MODE_WRITE) still runs so the
        // firmware's probes behave; only the flux landing is suppressed.
        // The 3.5" Sony path below IS this device's to write — no other
        // controller sees those accesses.
        if (sony_) {
            // 3.5" Sony write-back. Sony35Drive's writeFlux splices
            // the new transitions into its cached cell stream, then
            // runs MAME's `extract_sectors_from_track_mac_gcr6`
            // decoder over the result and pushes any complete
            // sector's 512-byte payload back into the attached
            // Disk35Image. Write protection is enforced inside
            // writeFlux (early-return on `isWriteProtected()`).
            std::vector<int64_t> fluxes;
            fluxes.reserve(fluxWriteCount_);
            for (uint32_t i = 0; i < fluxWriteCount_; ++i) {
                fluxes.push_back(static_cast<int64_t>(fluxWrite_[i]));
            }
            // Every timestamp here is already in IWM ticks except the
            // revolution anchor, which the DRIVE keeps in CPU cycles.
            // The controller's own bit period goes with them: the FSM emits
            // one bit every SW_WINDOW_MIDDLE → SW_WINDOW_END → MIDDLE round
            // trip, i.e. `2 × half_window_size()` ticks ([D] MAME iwm.cpp:508-533
            // against :335-347 @ mame0289 — 14, 16, 28 or 32). Without it the drive
            // quantised each stamp onto the medium's 14.62-tick cell grid and
            // dropped every ~84th bit on the floor.
            sony_->writeFlux(static_cast<int64_t>(fluxWriteStart_),
                             static_cast<int64_t>(when),
                             fluxes.empty() ? nullptr : fluxes.data(),
                             static_cast<int>(fluxes.size()),
                             sony_->revolutionAnchor(static_cast<int64_t>(revStart35_)) *
                                 POM2_IWM_TICKS_PER_CPU_CYCLE,
                             static_cast<int64_t>(2 * halfWindowSize()));
        }
        fluxWriteCount_ = 0;
        if (lastOnEdge) {
            fluxWrite_[fluxWriteCount_++] = when;
        }
        fluxWriteStart_ = when;
    } else {
        fluxWriteCount_ = 0;
    }
}

void IWMDevice::controlAccess(int offset, uint8_t data, bool isRead)
{
    // [D] MAME `iwm.cpp:173-294 @ mame0289 control`. Long function — split into:
    //   1. Phase 0-3 vs control-bit update (low 8 vs 8-15 offsets)
    //   2. Active state transition (motor-enable bit 4 of m_control)
    //   3. Read/write transition (Q7 bit 7 of m_control)
    //   4. Async-update scheduling for read-side timing
    //   5. mode_w / data_w dispatch on Q7H+Q6H+odd offset writes
    //
    // The phases (low 4 offsets) drive the head stepper on a real
    // Disk II. POM2's DiskIICard already owns the head — we keep the
    // raw bit tracking here so the IWM's `m_phases` mirrors MAME, but
    // don't re-invoke the stepper here (DiskIICard does it).

    sync(now_);
    if (offset < 8) {
        // Phases (offset 0..7 → phase bits 0..3, even=clear odd=set).
        // POM2's DiskIICard handles the 5.25" head-stepper effect of
        // these; in addition, we forward the 4-bit pattern to the
        // host-installed `phasesCb_` so a Sony 3.5" drive (the //c+
        // SmartPort target) can interpret them as a CA0/CA1/CA2/LSTRB
        // command bus. [D] MAME `iwm.cpp:177-182 @ mame0289` updates `m_phases` then
        // calls `update_phases()` which in turn fires `phases_cb`.
        const uint8_t bit = static_cast<uint8_t>(1u << ((offset >> 1) & 3));
        const uint8_t prev = phases_;
        if (offset & 1) phases_ |=  bit;
        else            phases_ &= ~bit;
        if (phases_ != prev && phasesCb_) phasesCb_(phases_);
        (void)data;
    } else {
        const uint8_t prevControl = control_;
        if (offset & 1) control_ |=  (1u << ((offset >> 1) & 7));
        else            control_ &= ~(1u << ((offset >> 1) & 7));
        // Bit 5 is the drive select: [B] IWM spec rev 19 p. 7 (page image),
        // "A 1 on this bit selects /ENBL2; a 0 selects /ENBL1". It is not
        // a Sony register-address bit. [D] MAME iwm.cpp:243-247 @ mame0289
        // turns it into devsel, and set_floppy re-sends the phases (:114).
        // POM2 calls `phasesCb_` on each change of the bit: a host may use
        // it as the head line (LironCard.h, "Wiring"), and its drive then
        // sees the same phases with the new `sel()`.
        if (((prevControl ^ control_) & 0x20) && phasesCb_) {
            phasesCb_(phases_);
        }
    }

    // Activate / deactivate based on m_control bit 4 (motor enable).
    // MAME line 190-241.
    {
        // POM2_TRACE_IWM_SENSE=1 also logs drive-enable edges — pairs
        // with the [SENSE]/[IWMST] lines to show whether a firmware
        // wait-for-spin-down can ever terminate.
        static const bool traceMot =
            std::getenv("POM2_TRACE_IWM_SENSE") != nullptr;
        const bool wantOn = (control_ & 0x10) != 0;
        const bool isOn   = active_ == MODE_ACTIVE;
        if (traceMot && wantOn != isOn)
            std::fprintf(stderr, "[IWMMODE] enable %s now=%llu mode=%02X\n",
                         wantOn ? "ON " : "OFF",
                         static_cast<unsigned long long>(now_), mode_);
    }
    if (control_ & 0x10) {
        if (active_ != MODE_ACTIVE) {
            active_      = MODE_ACTIVE;
            status_     |= 0x20;
            // [D] MAME `iwm.cpp:194-195 @ mame0289`: `m_floppy->mon_w(false)`. For 5.25"
            // DiskIICard fires the motor sample on its own $C0E9 path
            // and stays source of truth. For the 3.5" the enable edge
            // starts nothing: the motor follows the MotorOn / MotorOff
            // strobes. The disable edge presets the drive's latches
            // (`Sony35Drive::monW`).
            notifyMonW(false);
        }
    } else if (active_ == MODE_ACTIVE) {
        flushWrite();
        if (mode_ & 0x04) {
            // Timer mode: drop immediately to idle (MAME line
            // 226-234). `m_floppy->mon_w(true)` is fired here.
            writeClockStop();
            active_   = MODE_IDLE;
            rw_       = MODE_IDLE;
            rwState_  = S_IDLE;
            status_  &= ~0x20;
            whd_     &= ~0x40;
            notifyMonW(true);
        } else {
            // Choose the long or short delay from LATCH (constants above).
            // [D] MAME `iwm.cpp:235-239 @ mame0289` schedules an emu_timer for
            // `cycles_to_time(8388608)` and fires `m_devsel_cb`
            // with the current drive number BEFORE the timer
            // fires (so the host hub can pre-emptively recalc the
            // active device while the motor coasts to a stop).
            // POM2 records a deadline; `sync()` checks it on
            // entry and runs the drain when reached. The drive-
            // disable fire of `m_floppy->mon_w(true)` happens
            // when the timer expires (see sync()), NOT here.
            fireDevsel(static_cast<uint8_t>(
                (control_ & 0x20) ? 2 : 1));
            active_         = MODE_DELAY;
            delayDeadline_  = now_ + ((mode_ & 0x01) ? kLatchDisableDelayCycles
                                                     : kDriveDisableDelayCycles);   // stock time
        }
    }

    // Read or write follows L7 for as long as the enable is low, the timer's
    // run-out included. [B] IWM spec rev 19 p. 7 (page image): "The combination
    // of L7 and Motor-On and /underrun enables /WRREQ low"; p. 8: Motor-On is
    // "either /ENBL1 or /ENBL2 being low". [D] MAME iwm.cpp:190-241 @ mame0289
    // looks at L7 only while the motor latch is set.
    if (active_ != MODE_IDLE) {
        if ((control_ & 0x80) == 0x00) {
            // Q7 = 0 → read mode
            if (rw_ != MODE_READ) {
                if (rw_ == MODE_WRITE) {
                    flushWrite();
                    writeClockStop();
                }
                rw_              = MODE_READ;
                rwState_         = S_IDLE;
                nextStateChange_ = 0;
                syncUpdate_      = 0;
                asyncUpdate_     = 0;
                data_            = 0x00;
            }
        } else {
            // Q7 = 1 → write mode
            if (rw_ != MODE_WRITE) {
                rw_              = MODE_WRITE;
                rwState_         = S_IDLE;
                whd_            |= 0x40;
                nextStateChange_ = 0;
                writeDataLoaded_ = false;
                writeTail_ = 0;
                gcrFieldBytes_ = -1;
                writeClockStart();
                // [D] MAME `iwm.cpp:218-220 @ mame0289`:
                //   m_floppy->set_write_splice(
                //       cycles_to_time(m_flux_write_start));
                // The splice position pins the bit cell where a WOZ
                // re-master should start writing — Applesauce uses it
                // to keep round-trip parity. POM2's DiskImage exposes
                // a stub `setWriteSplice` (see DiskImage.h: WOZ1's
                // splice point, TRK +6650). Call site is here so the day the
                // stub gets a body, the splice arrives at the right
                // moment automatically. No-op on Sony35Drive — 3.5"
                // images don't carry a splice position.
                if (disk_) {
                    // DiskImage speaks LSS cycles (2 per CPU cycle);
                    // fluxWriteStart_ is in IWM ticks (7 per CPU cycle).
                    disk_->setWriteSplice(qt_,
                        (static_cast<int64_t>(fluxWriteStart_) * 2) /
                            POM2_IWM_TICKS_PER_CPU_CYCLE);
                }
            }
        }
    }

    // Steady-state devsel update (MAME line 243-247). Captures motor-
    // active drive-select transitions that aren't covered by the
    // MODE_DELAY-entry fire above (e.g. SEL bit flip while still
    // spinning).
    const uint8_t newDevsel = (active_ != MODE_IDLE)
        ? ((control_ & 0x20) ? 2 : 1)
        : 0;
    fireDevsel(newDevsel);

    // Read-side state reset ([D] MAME iwm.cpp:249-250 @ mame0289).
    if ((control_ & 0xC0) == 0x40 &&
        active_ == MODE_ACTIVE && rw_ == MODE_READ) {
        rsh_ = 0;
    }

    // Asynchronous mode: the data register clears 14 FCLK after a VALID
    // DATA READ. [B] IWM spec rev 19 p. 3 (page image): "the data register
    // will latch the shift register when a one is shifted into the MSB and
    // will be cleared 14 FCLK periods (about 2 uS) after a valid data read
    // takes place (a valid data read being defined as both /DEV being low
    // and D7 (the msb) outputting a one from the data register for at least
    // one FCLK period)". So only a READ that selects the data register
    // (L7 = L6 = 0, enabled) arms it. [D] MAME iwm.cpp:284-285 @ mame0289
    // arms it on ANY access with Q7 low — a status read, a phase line or a
    // write cleared a byte nobody had read. An odd read selects the register
    // but drives nothing (drivesBus): nobody read it either. `14` is in IWM
    // ticks, the FSM's unit (left raw in the CPU-cycle era it fired 7x late,
    // then "fixed" to 2). [A] UncleBernie, Applefritter node 33721 #43 and
    // #45 (rev B bench): D7 sometimes held for 15 FCLK. [F] The trigger
    // for the extra tick. Sweep RDDATA against /DEV on a rev B. POM2
    // always schedules the nominal 14.
    if (isRead && drivesBus(offset) && active_ && !(control_ & 0xC0) && !isSync() && (data_ & 0x80)) {
        asyncUpdate_ = lastSync_ + 14;
    }

    // [B] IWM spec rev 19 p. 7 (page image): A0 and the new L7 and L6
    // all high select a write, to mode with MOTOR-ON low, data otherwise.
    // [D] MAME iwm.cpp:287-293 @ mame0289.
    if ((control_ & 0xC0) == 0xC0 && (offset & 1)) {
        if (active_) { if (!busCapture_) dataW(data); }
        else         modeW(data);
    }
}

void IWMDevice::modeW(uint8_t data)
{
    // [B] IWM spec rev 19 p. 9 (page image): status D0-D4 mirror mode.
    // [D] MAME `iwm.cpp:296-309 @ mame0289 mode_w`.
    mode_   = data;
    status_ = static_cast<uint8_t>((status_ & 0xE0) | (data & 0x1F));
}

void IWMDevice::dataW(uint8_t data)
{
    // MAME `iwm.cpp:311-318 @ mame0289 data_w`. Three side effects in order:
    //   1. Always latch the data byte ([D] MAME's own read() returns it only
    //      while the drive is active: `m_active ? m_data : 0xff`, :127-131).
    //   2. In sync write mode, mirror the byte into the write shift
    //      register IMMEDIATELY (the FSM also copies data_ into wsh_ at
    //      SW_WINDOW_LOAD, but a CPU write that lands between two cells
    //      should be seen by the next bit-out without an extra round
    //      trip — MAME parity).
    //   3. Clear WHD bit 7, "data loaded", in asynchronous mode (bit 1)
    //      whatever the latch bit says. [B] Apple (B. Bailey), IWM operation
    //      notes, 29 Nov 1983, sheet 2 (page image): "The handshake bit is
    //      set by the end of the parallel load and reset by the write data
    //      command"; US 4,742,448 col. 10: the same, no latch condition.
    //      [D] MAME iwm.cpp:311-318 @ mame0289 tests the latch bit, so a mode
    //      $0E or $0A write underruns there at its first load. [F] The bit
    //      in SYNCHRONOUS mode, where nothing documents it: cleared with the
    //      latch bit only, as MAME. Settled by: the register read back on a
    //      real IWM after a synchronous store.
    // [B] Apple, "IWM: Some Undocumented Features" (1984-04-10) p. 1 (page
    // image): in asynchronous writes, "for 9 FCLK periods after the shift
    // register load, writes to the write latch are disabled", so a store
    // whose false read loaded the latch can be lost. Not modelled: every
    // store is taken. [F] What starts the 9 periods in that case: the text
    // allows two readings. Settled by: two stores a few cycles apart on a
    // real IWM, read back. [B] Bailey, 29 Nov 1983, sheet 2 (page image): the
    // first load ends "Eight +/- 1/2 FCLOCKS after set L7", so an indexed
    // store's false read starts it and the store 7 FCLK later falls inside.
    data_ = data;
    if (isSync() && rw_ == MODE_WRITE) {
        wsh_ = data;
    }
    if (mode_ & 0x03) {
        whd_ &= 0x7F;
        writeDataLoaded_ = true;
    }
}

// [D] MAME's IWM window sizes are in IWM-clock ticks (the //c / //c+ runs
// the IWM off A2BUS_7M ≈ 7.16 MHz — `apple2e.cpp:5320` @ mame0289),
// and since 2026-09-01 so is POM2's state machine
// (`POM2_IWM_TICKS_PER_CPU_CYCLE`, CpuClock.h). The constants below are
// therefore MAME's own, unscaled: dividing them by ≈ 7 used to collapse
// 14/16 to 2 and 7/8 to 1, which made two of the four window settings
// indistinguishable and left no edge placeable inside a 14.62-tick Sony
// cell. `window_size` row 0x18 is 16, not 18 (iwm.cpp:349-361 @ mame0289),
// and row 0x10 is the spec's 32, not MAME's 36 (see windowSize).

uint64_t IWMDevice::halfWindowSize() const
{
    // [B] Apple IWM spec rev 19 p. 4 (page image): the first read window
    // starts at 7 or 8 clocks. A slow clock spans two FCLK. This gives
    // the four FCLK cases below. The Q3 branch is separate.
    // [D] MAME `iwm.cpp:335-347 @ mame0289 half_window_size`, VERBATIM — the state machine
    // is clocked in IWM ticks now (7 per CPU cycle, CpuClock.h), which is
    // the unit these numbers were always in. They used to be divided by 7
    // and rounded, which collapsed 14/16 to 2 and 7/8 to 1: two of the four
    // window settings became indistinguishable, and none of them could place
    // an edge inside a 14.2-tick Sony cell.
    if (q3ClockActive_) {
        return (mode_ & 0x08) ? 2 : 4;
    }
    switch (mode_ & 0x18) {
        case 0x00: return 14;
        case 0x08: return 7;
        case 0x10: return 16;
        case 0x18: return 8;
    }
    return 14;
}

uint64_t IWMDevice::windowSize() const
{
    // [D] MAME `iwm.cpp:349-361 @ mame0289 window_size`, verbatim except row
    // 0x10. See halfWindowSize.
    if (q3ClockActive_) {
        return (mode_ & 0x08) ? 4 : 8;
    }
    switch (mode_ & 0x18) {
        case 0x00: return 28;
        case 0x08: return 14;
        // [B] IWM spec rev 19 p. 4 (page image), the read windows of "slow
        // 8M": 8-23 / 24-39 / 40-55 periods of FCLK/2 for 1 / 01 / 001 — a
        // 32-FCLK window after the 16-tick half window; p. 2: "in 8M and slow
        // mode the cell time will be 32 periods". [D] MAME iwm.cpp:357 @
        // mame0289 (and master @ 701cae98) reads 36. The UniDisk 3.5's own
        // IWM (8 MHz FCLK) selects this row for the 4 µs SmartPort cable:
        // mode $17, [C] unidisk.bin $EBFD-$EC04, called by its receiver
        // ($EA31) and its sender ($EB15). The //c, //c Plus and Liron never
        // do. POM2 serves the UniDisk's bus bytes at the protocol level, so
        // only its idle noise (noiseTransition) sees this window.
        case 0x10: return 32;
        // MAME `iwm.cpp:358 @ mame0289` reads 16 here. POM2 carried 18 — a transcription
        // slip, not a scaling choice: every other row is copied verbatim.
        // The //c, //c+ and Liron firmware never select mode bits 4+3
        // together ([C] the UniDisk 3.5's own ROM does, $1F at $E58A, on the
        // drive's IWM), so nothing in the corpus moved; it is fixed so the table can be diffed against
        // upstream without a false positive.
        case 0x18: return 16;
    }
    return 28;
}

uint64_t IWMDevice::readRegisterUpdateDelay() const
{
    // MAME `iwm.cpp:363-366 @ mame0289`: 4 IWM ticks when mode bit 3 is set, 8
    // otherwise. [B] Bailey, 29 Nov 1983, sheet 1 (page image): once the MSB
    // is in, the register "will not re-load for 2 data shifts + 4 FCLOCKS (8
    // FCLOCKS in slow mode)", and shifting begins "when it is fed a 1", so
    // leading zeros prolong the hold. IWM spec rev 19 p. 3 (page image): two
    // bit times plus four CLK periods.
    return (mode_ & 0x08) ? 4 : 8;
}

void IWMDevice::writeClockStart()
{
    // [D] MAME `iwm.cpp:368-376 @ mame0289`. With Q3 inactive on //c+, just records
    // the splice cycle.
    if (isSync() && q3Clock_) {
        q3ClockActive_ = true;
        lastSync_      = now_ * POM2_IWM_TICKS_PER_CPU_CYCLE;
    }
    fluxWriteStart_ = lastSync_;
    fluxWriteCount_ = 0;
    // [D] MAME `iwm.cpp:342-343 @ c690a9ed43`: `m_floppy->write_start(cycles_to_time(
    // m_last_sync))`. That is where the destination cylinder/side is latched and where the
    // "no medium / motor off" refusal lives (floppy.cpp:1261-1279 @ 7870bf4b4a); POM2 was
    // calling neither, so a step between the last flux and the flush wrote
    // the previous track's bits onto the new one.
    if (sony_) sony_->writeStart();
}

void IWMDevice::writeClockStop()
{
    // [D] MAME `iwm.cpp:378-385 @ mame0289`.
    if (q3ClockActive_) {
        q3ClockActive_ = false;
        lastSync_      = now_ * POM2_IWM_TICKS_PER_CPU_CYCLE;
    }
    fluxWriteStart_ = 0;
}

int64_t IWMDevice::nextTransition(int64_t from) const
{
    // `from` and the return value are IWM ticks. Dispatch by form factor,
    // and convert at each backend's own boundary:
    //  * 3.5" Sony: `Sony35Drive` speaks the same tick timeline (that is
    //    what makes a 2 µs cell 14.2 units wide instead of 2). Only the
    //    revolution anchor has to be scaled, since it is latched from the
    //    host's CPU-cycle clock.
    //  * 5.25" Disk II: `DiskImage`'s flux events live in LSS-cycle space
    //    (= 2× CPU cycles) — see DiskIICard `lssCycle = cpuCycleTotal * 2`.
    //    So an LSS cycle is 3.5 ticks. The halving is exact in the
    //    tick→LSS direction (7 ticks = 2 LSS cycles); the return trip
    //    rounds down by at most half a tick, which is 1/224 of a 5.25"
    //    bit cell.
    if (sony_) {
        const int64_t t = sony_->nextTransition(
            from, sony_->revolutionAnchor(static_cast<int64_t>(revStart35_)) *
                      POM2_IWM_TICKS_PER_CPU_CYCLE);
        if (t != INT64_MAX) return t;
        return noiseTransition(from);
    }
    if (disk_) {
        const int64_t fromLss = (from * 2) / POM2_IWM_TICKS_PER_CPU_CYCLE;
        const int64_t t = disk_->getNextTransition(qt_, fromLss);
        if (t != DiskImage::kFluxNever)
            return (t * POM2_IWM_TICKS_PER_CPU_CYCLE) / 2;
    }
    return noiseTransition(from);
}

int64_t IWMDevice::noiseTransition(int64_t from) const
{
    // No media, or an unformatted track. [B] Sather, Understanding the Apple
    // II p. 9-11 (quoted in DiskFormatMap.h): with no field reversals "the
    // MC3470 starts putting out false read pulses", so the shift register
    // keeps assembling garbage bytes with bit 7 set. [C] The boot firmware
    // relies on it: its wait-for-byte loops have no timeout (`LDA $C08C,X` /
    // BPL at $C65E, roms/apple2c-32Kv0.rom; `LDA $C0EC` / BPL in the //c Plus
    // ROM's bank 1), and only bytes drain the retry count and lead to its "no
    // disk" path (//c "Check Disk Drive", //c+ "UNABLE TO FIND A BOOTABLE
    // DISK ONLINE."). [D] MAME does not do it: floppy.cpp:1177-1178 @ mame0289
    // returns `never` with no image, and its walker shifts in 0-bits only.
    // [F] What the read line of an EMPTY 3.5" drive carries, and the density
    // of the pulses here. Settled by: RDDATA captured on a real Sony drive
    // with no disk in it.
    const uint64_t w = windowSize() ? windowSize() : 1;
    // Deterministic LCG keyed on the window index: reproducible for tests,
    // yet straddles window boundaries so the SR accumulates a mix of 1s and
    // 0s (rsh_ reaches 0x80 within a few windows -> byte ready).
    uint64_t s = static_cast<uint64_t>(from) / w;
    s = s * 6364136223846793005ULL + 1442695040888963407ULL;
    const int64_t span = static_cast<int64_t>(w + 1 + ((s >> 33) % (2 * w + 1)));
    return from + span;
}

void IWMDevice::sync(uint64_t nowCycles)
{
    // [D] MAME `iwm.cpp:387-543 @ mame0289 sync`. Verbatim port of the read/write
    // state-machine walker. The read side rebuilds the SR data byte
    // by sliding a window over flux transitions from the disk image;
    // the write side drains the CPU's loaded data byte into the IWM
    // shift register, scheduling flux events into `fluxWrite_`.

    // Drive-disable delay drain ([D] MAME `iwm.cpp:83-97 @ mame0289 update_timer_tick`).
    // The MAME implementation runs this from an emu_timer at the
    // scheduled deadline; POM2 has no timer system so we check the
    // deadline at every sync() entry instead. Idempotent: zeroing
    // `delayDeadline_` after the transition stops it from re-firing.
    //
    // Side effects (in MAME order, line 86-95):
    //   * flush_write — drain any pending flux events
    //   * m_active = MODE_IDLE; m_rw = MODE_IDLE; m_rw_state = S_IDLE
    //   * m_floppy->mon_w(true)  — motor off, real on the 3.5" Sony
    //                              path; 5.25" Disk II spin-down is
    //                              owned by DiskIICard (see notifyMonW)
    //   * m_devsel_cb(0); m_devsel = 0
    //   * m_status &= ~0x20; m_whd &= ~0x40
    // The deadline is stock time like every stamp here: tick() converts the
    // CPU's cycles to the crystal's before they reach sync().
    if (active_ == MODE_DELAY &&
        delayDeadline_ != 0 &&
        nowCycles >= delayDeadline_) {
        flushWrite();
        active_     = MODE_IDLE;
        rw_         = MODE_IDLE;
        rwState_    = S_IDLE;
        notifyMonW(true);
        fireDevsel(0);
        status_    &= ~0x20;
        whd_       &= ~0x40;
        delayDeadline_ = 0;
    }
    if (!active_) return;
    // From here down the clock is IWM TICKS, seven per CPU cycle
    // (CpuClock.h). Everything crossing back out — the delay deadline
    // above, `now_`, the snapshot — stays in CPU cycles.
    const uint64_t nextSync = nowCycles * POM2_IWM_TICKS_PER_CPU_CYCLE;
    // Bound the catch-up (see kMaxSyncCatchUpTicks). Snapping `lastSync_`
    // forward discards the bit cells in between — which is exactly what a
    // drive nobody was reading did with them anyway — and costs a bounded
    // walk instead of an unbounded one. `nextStateChange_` goes with it: left at
    // 0 under a state other than S_IDLE, the window it closes put `lastSync_`
    // back at the start of time and the whole timeline was walked after all.
    if (nextSync > lastSync_ && nextSync - lastSync_ > kMaxSyncCatchUpTicks) {
        static bool warnedCatchUp = false;
        if (!warnedCatchUp) {
            warnedCatchUp = true;
            pom2::log().debug("IWM",
                "sync gap beyond one platter revolution — timeline snapped "
                "forward (idle drive re-enabled, or a restored snapshot)");
        }
        lastSync_        = nextSync - kMaxSyncCatchUpTicks;
        nextStateChange_ = lastSync_;
        syncUpdate_      = 0;
        asyncUpdate_     = 0;
    }
    switch (rw_) {
        case MODE_IDLE:
            lastSync_ = nextSync;
            break;

        case MODE_READ: {
            int64_t nextFluxChange = 0;
            while (nextSync > lastSync_) {
                if (nextFluxChange <= static_cast<int64_t>(lastSync_)) {
                    // [D] MAME iwm.cpp:402 @ mame0289 (and master) asks for
                    // the first transition after `m_last_sync+1` — an
                    // attotime, so it skips only a flux in the open tick after
                    // the last sync. POM2's backends return whole ticks,
                    // floored, so the same +1 here — which POM2 used to add —
                    // silently DROPPED any flux
                    // landing exactly one tick past the last sync point, and
                    // that is not a rare alignment: `lastSync_` is parked on
                    // the caller's poll boundary every time a sync() call runs
                    // out of time mid-window, so it lands one tick short of a
                    // transition regularly. `nextFluxChange` is a local reset
                    // to 0 on every entry, so the recompute happens on every
                    // call and the same transition is skipped for good — a 1
                    // bit read as a 0, roughly once every 35 bytes. Invisible
                    // while the clock was whole CPU cycles (the resolution hid
                    // it in bigger errors); the dominant fault once the tick
                    // clock made everything else line up. A deliberate
                    // divergence from MAME, pinned by sony35_iwm_read_path.
                    nextFluxChange = nextTransition(static_cast<int64_t>(lastSync_));
                    if (nextFluxChange <= static_cast<int64_t>(lastSync_)) {
                        nextFluxChange = static_cast<int64_t>(lastSync_ + 1);
                    }
                }
                if (nextSync < nextStateChange_) {
                    lastSync_ = nextSync;
                    break;
                }
                if (lastSync_ < nextStateChange_) {
                    lastSync_ = nextStateChange_;
                }
                switch (rwState_) {
                    case S_IDLE:
                        rsh_              = 0x00;
                        rwState_          = SR_WINDOW_EDGE_0;
                        nextStateChange_  = lastSync_ + windowSize();
                        syncUpdate_       = 0;
                        asyncUpdate_      = 0;
                        break;
                    case SR_WINDOW_EDGE_0:
                    case SR_WINDOW_EDGE_1: {
                        // [A] UncleBernie, Applefritter node 33721 #14 and
                        // #41: rev A could see two pulses only 10 FCLK apart
                        // in slow 7M. Rev B filters close pulses. This FSM
                        // ignores new edges during the half window. Its
                        // cutoff is not a measurement of either revision.
                        const uint64_t endw = nextStateChange_ +
                            (rwState_ == SR_WINDOW_EDGE_0 ? windowSize() : halfWindowSize());
                        if (rwState_ == SR_WINDOW_EDGE_0 &&
                            static_cast<int64_t>(endw) >= nextFluxChange &&
                            static_cast<int64_t>(nextSync) >= nextFluxChange) {
                            lastSync_        = static_cast<uint64_t>(nextFluxChange);
                            nextStateChange_ = lastSync_;
                            rwState_         = SR_WINDOW_EDGE_1;
                            break;
                        }
                        if (nextSync < endw) {
                            lastSync_ = nextSync;
                            break;
                        }
                        rsh_ = static_cast<uint8_t>(
                            (rsh_ << 1) | (rwState_ == SR_WINDOW_EDGE_1 ? 1 : 0));
                        nextStateChange_ = lastSync_ = endw;
                        rwState_         = SR_WINDOW_EDGE_0;
                        if (isSync()) {
                            if (rsh_ >= 0x80) {
                                data_ = rsh_;
                                rsh_  = 0;
                            } else if (rsh_ >= 0x04) {
                                data_       = rsh_;
                                syncUpdate_ = 0;
                            } else if (rsh_ >= 0x02) {
                                syncUpdate_ = lastSync_ + readRegisterUpdateDelay();
                            }
                        } else if (rsh_ >= 0x80) {
                            data_         = rsh_;
                            asyncUpdate_  = 0;
                            rsh_          = 0;
                        }
                        break;
                    }
                }
            }
            if (syncUpdate_ && syncUpdate_ <= lastSync_) {
                if (isSync()) data_ = rsh_;
                syncUpdate_ = 0;
            }
            if (asyncUpdate_ && asyncUpdate_ <= lastSync_) {
                if (!isSync()) data_ = 0;
                asyncUpdate_ = 0;
            }
            break;
        }

        case MODE_WRITE: {
            // Asynchronous cadence, in half cells: the first load, its first
            // flux one half cell later, and each next byte loaded as the last
            // cell of the one before ends, so the cells run on evenly.
            // [B] Bailey, 29 Nov 1983, sheet 2 (page image): "Eight +/- 1/2
            // FCLOCKS after set L7 the parallel load ends. After 8 more
            // FCLOCKS the MSB ... will cause the WRDATA output to toggle";
            // each later load ends 8 cells after the last. US 4,742,448 col. 9
            // says the same in CLK. [A] A real Liron in mode $07: the first
            // WRDATA edge 3.95 us after /WRREQ falls, 28 FCLK, 14 CLK
            // (robertrico/a2m2053_controller @ 9eb1d0f,
            // docs/captures/m6/2026-10-12_pr5_packet-start_20us.png). [D] MAME
            // iwm.cpp:483 @ mame0289 has the first flux after half of that.
            while (nextSync > lastSync_) {
                if (nextSync < nextStateChange_ || !(whd_ & 0x40)) {
                    lastSync_ = nextSync;
                    break;
                }
                if (lastSync_ < nextStateChange_) {
                    lastSync_ = nextStateChange_;
                }
                switch (rwState_) {
                    case S_IDLE:
                        fluxWriteCount_ = 0;
                        if (mode_ & 0x02) {
                            // [B] IWM spec rev 19 p. 2 (page image): "In
                            // asynchronous mode the write shift register is
                            // loaded every 8 bit cell times starting seven CLK
                            // periods after the write state begins", and "In
                            // fast mode the CLK clock is equivalent to the
                            // clock input on FCLK. In slow mode CLK is
                            // equivalent to the clock input on FCLK divided by
                            // two". Bailey and the patent say about eight:
                            // half a cell is 7 or 8 CLK and fits the scope
                            // capture above. [D] MAME iwm.cpp:483 @ mame0289
                            // uses 7 FCLK in every mode. Every Sony write runs in fast mode
                            // ($0F on the //c Plus, $1F on the UniDisk); the
                            // one slow async mode in use, the UniDisk's bus
                            // mode $17, has its bytes served by the protocol
                            // layer. Pinned by `iwm_device` (async load).
                            rwState_         = SW_WINDOW_LOAD;
                            rwBitCount_      = 8;
                            nextStateChange_ = lastSync_ + halfWindowSize();
                        } else {
                            wsh_             = data_;
                            rwState_         = SW_WINDOW_MIDDLE;
                            nextStateChange_ = lastSync_ + halfWindowSize();
                        }
                        break;
                    case SW_WINDOW_LOAD:
                        if (whd_ & 0x80) {
                            // Underrun — CPU didn't load next byte in
                            // time. Only warn if the CPU had actually
                            // started a write sequence (≥1 dataW since
                            // entering MODE_WRITE); the spurious case
                            // where firmware probes Q7=1 with no
                            // intent to write would otherwise fire
                            // this every boot/media-change because
                            // whd_'s cold value (0xBF) has bit 7 set.
                            // The 5.25" path is written by DiskIICard, and
                            // SmartPort probes also exercise this shadow FSM
                            // without a Sony selected. Neither is an IWM
                            // disk-write failure. Keep real 3.5" diagnostics
                            // bounded even if guest software retries forever.
                            static std::atomic_flag warned = ATOMIC_FLAG_INIT;
                            // 341-0438-A drains the shifter before lowering Q7.
                            // Sony35Drive's GCR field after D5 AA AD has one
                            // sector byte, 699 encoded bytes, four checksum
                            // bytes and DE AA FF. The hardware still drops
                            // WHD bit 6 on this intentional stop.
                            const bool complete = gcrFieldBytes_ == 1 + 699 + 4 + 3 &&
                                                  writeTail_ == 0xdeaaff;
                            if (writeDataLoaded_ && sony_ && !complete &&
                                !warned.test_and_set(std::memory_order_relaxed)) {
                                pom2::log().warn("IWM", "3.5-inch write underrun (further occurrences suppressed)");
                            }
                            flushWrite(nextSync);
                            writeClockStop();
                            whd_      &= ~0x40;
                            lastSync_  = nextSync;
                            rwState_   = SW_UNDERRUN;
                        } else {
                            wsh_             = data_;
                            rwState_         = SW_WINDOW_MIDDLE;
                            whd_            |= 0x80;
                            if (sony_) {
                                writeTail_ = ((writeTail_ << 8) | wsh_) & 0xffffff;
                                if (writeTail_ == 0xd5aaad) gcrFieldBytes_ = 0;
                                else if (gcrFieldBytes_ >= 0 && gcrFieldBytes_ < 708)
                                    ++gcrFieldBytes_;
                            }
                            // [D] MAME iwm.cpp:504 @ mame0289 takes 7 off: see
                            // the cadence note above.
                            nextStateChange_ = lastSync_ + halfWindowSize();
                        }
                        break;
                    case SW_WINDOW_MIDDLE:
                        if (wsh_ & 0x80) {
                            if (fluxWriteCount_ < fluxWrite_.size()) {
                                fluxWrite_[fluxWriteCount_++] = lastSync_;
                            }
                        }
                        wsh_             = static_cast<uint8_t>(wsh_ << 1);
                        rwState_         = SW_WINDOW_END;
                        nextStateChange_ = lastSync_ + halfWindowSize();
                        break;
                    case SW_WINDOW_END:
                        if (fluxWriteCount_ == fluxWrite_.size()) {
                            flushWrite();
                        }
                        if (mode_ & 0x02) {
                            --rwBitCount_;
                            if (rwBitCount_ == 0) {
                                rwState_         = SW_WINDOW_LOAD;
                                rwBitCount_      = 8;
                                nextStateChange_ = lastSync_;
                            } else {
                                rwState_         = SW_WINDOW_MIDDLE;
                                nextStateChange_ = lastSync_ + halfWindowSize();
                            }
                        } else {
                            nextStateChange_ = lastSync_ + halfWindowSize();
                            rwState_         = SW_WINDOW_MIDDLE;
                        }
                        break;
                    case SW_UNDERRUN:
                        lastSync_ = nextSync;
                        break;
                }
            }
            break;
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────
// Snapshot / rewind — see the header for why the timestamps matter
// ─────────────────────────────────────────────────────────────────────────

namespace {
// 'IWM1' held the state-machine timestamps in CPU cycles. They are IWM ticks
// since 2026-09-01 (seven per CPU cycle, CpuClock.h), which is a different
// number for the same instant — restoring a v1 blob verbatim would park the
// walker seven times too early and freeze the device until emulated time
// caught up. The loader accepts both and scales.
constexpr uint8_t kIwmBlobMagic[4]   = { 'I', 'W', 'M', '2' };
constexpr uint8_t kIwmBlobMagicV1[4] = { 'I', 'W', 'M', '1' };
}  // namespace

void IWMDevice::appendSnapshotState(std::vector<uint8_t>& out) const
{
    auto putU8  = [&](uint8_t v) { out.push_back(v); };
    auto putU32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    auto putU64 = [&](uint64_t v) {
        for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };

    out.insert(out.end(), kIwmBlobMagic, kIwmBlobMagic + 4);

    // emuCycles timestamps — the whole point of this blob.
    putU64(now_);
    putU64(revStart35_);
    putU64(lastSync_);
    putU64(nextStateChange_);
    putU64(syncUpdate_);
    putU64(asyncUpdate_);
    putU64(fluxWriteStart_);
    putU64(delayDeadline_);

    // Pending flux-write window: count-prefixed, live entries only.
    const uint32_t n = (fluxWriteCount_ <= fluxWrite_.size())
                           ? fluxWriteCount_
                           : static_cast<uint32_t>(fluxWrite_.size());
    putU32(n);
    for (uint32_t i = 0; i < n; ++i) putU64(fluxWrite_[i]);

    putU32(q3Clock_);
    putU8(q3ClockActive_ ? 1 : 0);

    putU32(static_cast<uint32_t>(qt_));
    putU32(static_cast<uint32_t>(active_));
    putU32(static_cast<uint32_t>(rw_));
    putU32(static_cast<uint32_t>(rwState_));

    putU8(data_);
    putU8(whd_);
    putU8(mode_);
    putU8(status_);
    putU8(control_);
    putU8(rwBitCount_);
    putU8(rsh_);
    putU8(wsh_);
    putU8(devsel_);

    // Appended after the v1 layout (old blobs simply end here — the
    // loader treats them as optional): the CA0-CA2/LSTRB phase lines and
    // the write-underrun-warn latch. Rewinding mid-3.5"-command-strobe
    // kept the *live* phases, so the next LSTRB decoded the wrong Sony
    // register.
    putU8(phases_);
    putU8(writeDataLoaded_ ? 1 : 0);
    // v1.2 tail: the CPU count `now_` was last converted from (tick()). A
    // restore without it re-anchors on the next tick and drops the span
    // since the last one; under an accelerator `now_` is not the CPU's count
    // and that span cannot be re-derived (bug hunt 2026-12-10).
    putU64(lastCpu_);
    putU64(lostCycles_);
    putU8(cpuAnchored_ ? 1 : 0);   // a state saved before the first tick is NOT anchored
    // v1.3 tail, written only while non-zero: the crystal's lead over a CPU
    // running below the stock clock (tick()). Without it the blob is the
    // v1.2 one byte for byte, which 1.3.3 and older read (they accept a
    // 17-byte tail or none and refuse anything else).
    if (gainedCycles_ != 0) putU64(gainedCycles_);
}

bool IWMDevice::loadSnapshotState(const uint8_t* data, size_t n, bool commit)
{
    if (data == nullptr || n < 4) return false;
    const bool v1 = std::memcmp(data, kIwmBlobMagicV1, 4) == 0;
    if (!v1 && std::memcmp(data, kIwmBlobMagic, 4) != 0) return false;

    size_t pos = 4;
    bool   ok  = true;
    auto need = [&](size_t k) { if (n - pos < k) { ok = false; return false; } return true; };
    auto getU8 = [&]() -> uint8_t {
        if (!need(1)) return 0;
        return data[pos++];
    };
    auto getU32 = [&]() -> uint32_t {
        if (!need(4)) return 0;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(data[pos++]) << (8 * i);
        return v;
    };
    auto getU64 = [&]() -> uint64_t {
        if (!need(8)) return 0;
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(data[pos++]) << (8 * i);
        return v;
    };

    // Decode into locals first: a truncated blob must not leave the device
    // half-restored (that would be worse than not restoring at all — the
    // timestamps would be a mix of two different points in time).
    const uint64_t nowV      = getU64();
    const uint64_t revV      = getU64();
    const uint64_t lastV     = getU64();
    const uint64_t nextV     = getU64();
    const uint64_t syncV     = getU64();
    const uint64_t asyncV    = getU64();
    const uint64_t fluxStart = getU64();
    const uint64_t delayV    = getU64();
    if (!ok) return false;

    const uint32_t fwCount = getU32();
    if (!ok || fwCount > fluxWrite_.size()) return false;
    std::vector<uint64_t> flux;
    flux.reserve(fwCount);
    for (uint32_t i = 0; i < fwCount; ++i) {
        const uint64_t e = getU64();
        if (!ok) return false;
        flux.push_back(e);
    }

    const uint32_t q3      = getU32();
    const uint8_t  q3Act   = getU8();
    const uint32_t qtV     = getU32();
    const uint32_t activeV = getU32();
    const uint32_t rwV     = getU32();
    const uint32_t rwStV   = getU32();
    const uint8_t  dataV   = getU8();
    const uint8_t  whdV    = getU8();
    const uint8_t  modeV   = getU8();
    const uint8_t  statV   = getU8();
    const uint8_t  ctrlV   = getU8();
    const uint8_t  bitsV   = getU8();
    const uint8_t  rshV    = getU8();
    const uint8_t  wshV    = getU8();
    const uint8_t  devselV = getU8();
    if (!ok) return false;

    // Optional v1.1 tail — absent from blobs written before phases_ and
    // writeDataLoaded_ were serialized; those keep the live values. A
    // single leftover byte is neither format: that is a truncated v1.1
    // blob, and a truncated blob is rejected, never half-applied.
    if (n - pos == 1) return false;
    const bool    hasPhaseTail = (n - pos >= 2);
    const uint8_t phasesV      = hasPhaseTail ? data[pos]     : 0;
    const uint8_t wdlV         = hasPhaseTail ? data[pos + 1] : 0;
    // Optional v1.2 tail (the CPU anchor, the accelerator's lead, whether
    // the anchor is set): all seventeen bytes or none. Optional v1.3 tail
    // after it: the crystal's lead over a CPU below stock, eight bytes,
    // present only when non-zero.
    const size_t  afterPhase   = hasPhaseTail ? pos + 2 : pos;
    const size_t  tailBytes    = hasPhaseTail ? n - afterPhase : 0;
    if (tailBytes != 0 && tailBytes != 17 && tailBytes != 25) return false;
    const bool    hasCpuTail   = tailBytes >= 17;
    uint64_t      lastCpuV = 0, lostV = 0, gainedV = 0;
    if (hasCpuTail)
        for (int i = 0; i < 8; ++i) {
            lastCpuV |= static_cast<uint64_t>(data[afterPhase + static_cast<size_t>(i)]) << (8 * i);
            lostV    |= static_cast<uint64_t>(data[afterPhase + 8 + static_cast<size_t>(i)]) << (8 * i);
        }
    if (tailBytes == 25)
        for (int i = 0; i < 8; ++i)
            gainedV |= static_cast<uint64_t>(data[afterPhase + 17 + static_cast<size_t>(i)]) << (8 * i);
    if (lostV > lastCpuV) return false;
    // tick() nets the two offsets, so never both; the writer leaves a zero
    // lead out; and the crystal's count must not wrap past the CPU's.
    if (tailBytes == 25 && (gainedV == 0 || lostV != 0 || gainedV > UINT64_MAX - lastCpuV))
        return false;
    const bool    anchoredV    = hasCpuTail && data[afterPhase + 16] != 0;

    // v1 wrote the FSM clock in CPU cycles; scale those fields into ticks.
    // `now_`, `revStart35_` and `delayDeadline_` were and remain cycles at the CPU's rate, on the crystal's time (tick() converts an accelerated span, faster or slower than stock: setStockSpan).
    const uint64_t k = v1 ? POM2_IWM_TICKS_PER_CPU_CYCLE : 1;

    // ── Plausibility gate on the timeline ────────────────────────────────
    // `lastSync_` and `now_` are absolute stamps on the SAME clock, and
    // `sync()` walks the distance between them one bit-cell window at a
    // time. Whenever the device is not MODE_IDLE that distance is at most
    // one video frame, because `tick()` runs every frame and every rw_ arm
    // (MODE_IDLE included) parks `lastSync_` on `nextSync`. A blob that says
    // otherwise did not come from this machine: either the two halves were
    // captured on different timelines or the file was crafted. Accepting one
    // hands `sync()` a gap of ~10¹¹ windows to close, on the CPU worker,
    // under `stateMutex` — the fuzz hang (F1). One revolution of slack is
    // ~12 frames, far more than any real capture needs.
    //
    // Rejecting, not clamping: a half-plausible timeline restored into a
    // live FSM is a worse state than no restore at all, and the contract
    // this function already documents is "false ⇒ device untouched".
    // The three mode words index switch statements and are compared against
    // named constants; a value outside the enum leaves the FSM in a state no
    // arm handles and no access can leave.
    if (activeV != MODE_IDLE && activeV != MODE_ACTIVE && activeV != MODE_DELAY)
        return false;
    if (rwV != MODE_IDLE && rwV != MODE_READ && rwV != MODE_WRITE)
        return false;
    if (rwStV > SW_UNDERRUN) return false;
    // Nor one of the other direction's: every change of direction goes back to
    // S_IDLE, and the walk of one never ends on a state of the other.
    if (rwV == MODE_READ && rwStV > SR_WINDOW_EDGE_1) return false;
    if (rwV == MODE_WRITE && (rwStV == SR_WINDOW_EDGE_0 || rwStV == SR_WINDOW_EDGE_1)) return false;
    // `× 7` must not wrap on the way to tick space either.
    if (nowV > UINT64_MAX / POM2_IWM_TICKS_PER_CPU_CYCLE ||
        lastV > UINT64_MAX / POM2_IWM_TICKS_PER_CPU_CYCLE ||
        nextV > UINT64_MAX / POM2_IWM_TICKS_PER_CPU_CYCLE)
        return false;
    // `revStart35_` escaped the gate entirely: it is stored raw and then
    // scaled as `int64_t(revStart35_) * POM2_IWM_TICKS_PER_CPU_CYCLE` on the
    // 3.5" read AND write paths (nextTransition / flushWrite), so a crafted
    // blob reached signed overflow — undefined behaviour, from a file. It is
    // an absolute CPU-cycle stamp on the same clock as `now_`, and the
    // revolution anchor can only sit within one revolution behind it.
    if (revV > static_cast<uint64_t>(INT64_MAX) / POM2_IWM_TICKS_PER_CPU_CYCLE)
        return false;
    if (revV > nowV) return false;
    const uint64_t nowTicks  = nowV * POM2_IWM_TICKS_PER_CPU_CYCLE;
    const uint64_t lastTicks = lastV * k;
    const uint64_t nextTicks = nextV * k;
    if (activeV != MODE_IDLE && (rwV == MODE_READ || rwV == MODE_WRITE)) {
        if (lastTicks > nowTicks) return false;
        if (nowTicks - lastTicks > kRevolutionTicks) return false;
        if (nextTicks > nowTicks &&
            nextTicks - nowTicks > kRevolutionTicks) return false;
    }

    if (!commit) return true;

    now_             = nowV;
    revStart35_      = revV;
    lastSync_        = lastV * k;
    nextStateChange_ = nextV * k;
    syncUpdate_      = syncV * k;
    asyncUpdate_     = asyncV * k;
    fluxWriteStart_  = fluxStart * k;
    delayDeadline_   = delayV;
    // The CPU anchor when the blob has it; else the next tick re-anchors.
    lastCpu_         = hasCpuTail ? lastCpuV : 0;
    lostCycles_      = hasCpuTail ? lostV : 0;   // an older blob: no lead (1:1)
    gainedCycles_    = gainedV;                  // absent: zero, as written
    cpuAnchored_     = anchoredV;

    fluxWrite_.fill(0);
    // The IWM stamps no flux before the window it opened (writeClockStart and
    // flushWrite empty the buffer when they move the start): one that says so
    // is not a machine's, and is dropped.
    fluxWriteCount_ = 0;
    for (const uint64_t stamp : flux)
        if (stamp >= fluxStart) fluxWrite_[fluxWriteCount_++] = stamp * k;

    q3Clock_       = q3;
    q3ClockActive_ = q3Act != 0;
    qt_            = static_cast<int>(qtV);
    active_        = static_cast<int>(activeV);
    rw_            = static_cast<int>(rwV);
    rwState_       = static_cast<int>(rwStV);
    data_          = dataV;
    whd_           = whdV;
    // A restore may land mid-field. Never reuse the previous disk's tail.
    writeTail_ = 0;
    gcrFieldBytes_ = -1;
    mode_          = modeV;
    status_        = statV;
    control_       = ctrlV;
    rwBitCount_    = bitsV;
    rsh_           = rshV;
    wsh_           = wshV;
    devsel_        = devselV;
    if (hasPhaseTail) {
        phases_          = phasesV;
        writeDataLoaded_ = wdlV != 0;
    }
    // Up to 1.3.3 an asynchronous byte's load came 7 ticks after the end of
    // the byte before it, with the first flux half a cell less 7 ticks after
    // the load. A load still pending between two bytes is such a blob's: do it
    // now with its flux where it was due, or that one cell is 7 ticks long.
    // (The first load of a burst, also pending, is at most half a cell after
    // the write window opens.) A byte not stored yet keeps its deadline.
    if (rw_ == MODE_WRITE && rwState_ == SW_WINDOW_LOAD && (mode_ & 0x02) &&
        !(whd_ & 0x80) && nextStateChange_ > lastSync_ && fluxWriteStart_ != 0 &&
        nextStateChange_ > fluxWriteStart_ + halfWindowSize()) {
        wsh_              = data_;
        whd_             |= 0x80;
        rwState_          = SW_WINDOW_MIDDLE;
        nextStateChange_ += halfWindowSize() - 7;
    }

    // Re-synchronise the host side. The hub / Sony drives / MIG mirrors
    // were NOT part of this blob and still hold their live state; firing
    // the callbacks unconditionally (fireDevsel's transition check would
    // stay silent when the restored value happens to equal the live one)
    // pushes the restored phases / SEL / drive-select down the wire.
    const bool wasRestoring = restoring_;
    restoring_ = true;
    if (phasesCb_) phasesCb_(phases_);
    if (devselCb_) devselCb_(devsel_);
    restoring_ = wasRestoring;
    // ...and then put the revolution anchor back, because those callbacks
    // reach a controller that answers by pointing the IWM at a drive
    // (`LironCard::onDevsel` -> `retargetIwm`, `SmartPortHub::retarget`), and
    // `setSony35` treats that as a LIVE wiring event: it re-anchors
    // `revStart35_` to `now_`. Right when a drive is really being attached;
    // wrong here, because this is the one field of the blob that says where
    // the 3.5" surface was under the head. Losing it put the track back at
    // cell 0, so a rewind mid-read resumed at the wrong angular position and
    // the firmware decoded a torn sector.
    revStart35_ = revV;
    return true;
}

}  // namespace pom2

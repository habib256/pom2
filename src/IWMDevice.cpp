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
// Each citation names its revision; a bare "MAME line" is mame0289
// (docs/dev/storage-iwm.md § IWM (`IWMDevice`); docs/archive/parite-iwm-2026-11-01.md).
//
// Adaptations from MAME:
//   * `attotime` / `machine().time()` → POM2's CPU cycle counter
//     (`uint64_t`, advanced by the caller via `tick(nowCycles)`).
//   * `emu_timer` → POM2 has no timer subsystem, so the emulated
//     drive-disable delay ([D] MAME `iwm.cpp:83-97 @ mame0289 update_timer_tick`)
//     runs inline from `sync()` when the recorded `delayDeadline_`
//     is reached; `tick()` runs every video frame, so it fires with
//     no $C0Ex traffic too.
//   * `floppy_image_device::get_next_transition(attotime)` →
//     `DiskImage::getNextTransition(qt, fromLssCycle)` for 5.25",
//     `Sony35Drive::nextTransition` for 3.5".
//   * `floppy_image_device::write_flux(start, end, count, transitions)` →
//     `DiskImage::writeFlux` / `Sony35Drive::writeFlux`.
//   * `m_devsel_cb` (host notifies drive select) → `devselCb_` fired
//     by `fireDevsel()` at MAME-faithful times: reset(0), MODE_DELAY
//     entry (1 or 2 before the timer), MODE_DELAY drain (0), and on
//     steady-state SEL transitions while active.
//   * `m_floppy->mon_w(motorOff)` → `notifyMonW(motorOff)`: 3.5" only.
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
#include "IWMDriveTimer.h"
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

// One platter revolution at 300 RPM (5.25") expressed in IWM ticks. The
// 3.5" zones are all faster (394-590 RPM), so this is the longest single
// revolution any drive POM2 models can have.
constexpr uint64_t kRevolutionTicks =
    (POM2_CPU_CLOCK_HZ / 5ull) * POM2_IWM_TICKS_PER_CPU_CYCLE;

// Ceiling on how much emulated time one `sync()` call may walk, one window
// (14-32 ticks) at a time, under `stateMutex`. Four revolutions is ~0.4 million
// iterations, a few milliseconds; a video frame is 119 210 ticks NTSC, 141 960
// PAL. A larger gap is not disk time: a drive re-enabled after minutes in
// MODE_IDLE (`lastSync_` stops tracking there), or a crafted snapshot, whose
// ~5·10¹¹ iterations (`now_` = 0xFFFFFFFF00, `lastSync_` = 0) would freeze the
// machine and the window (fuzz F1: the //c+ IWM section, the Liron blob, the
// //c external port). MAME's walker is unbounded.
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
    // [D] MAME `iwm.cpp:78-79 @ mame0289`: `m_devsel_cb(0)` once during reset.
    fireDevsel(0);
    // The phase lines dropped too: without this a Sony drive keeps acting
    // on the pre-reset CA0-CA2/LSTRB levels.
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
    // 5.25": nothing, on purpose. The IWM is a shadow there (read path
    // authoritative when iwmAuthoritative is set); DiskIICard owns motor,
    // spin-down and audio, and fires its own FloppySoundSink::motor on the
    // same $C0E8/$C0E9 access.
}

void IWMDevice::setFloppy(DiskImage* disk, int qt)
{
    // [D] MAME `iwm.cpp:99-115 @ mame0289 set_floppy`: with the motor enabled,
    // mon_w drops on the OLD drive, then rises on the NEW one. POM2 mirrors
    // this for the 3.5" only (DiskIICard owns the 5.25" motor).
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
        // Only the SEED for a drive that has no angle yet: its cell 0 is
        // under the head at `now_`. A turning disk
        // keeps its own anchor (Sony35Drive::revolutionAnchor): the //c Plus
        // firmware deselects the drive after every block, and re-anchoring
        // here would start every READ with cell 0 under the head: 173.7 s for
        // 1600 blocks whatever the interleave (timings per rotation model:
        // docs/dev/storage-sony35-gcr.md § Timing, measured). [D] MAME anchors
        // on `mon_w` spin-up only (floppy.cpp:809-839 @ mame0289).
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
    // [D] MAME `iwm.cpp:122-135 @ mame0289 read`, without its
    // side_effects_disabled() guard (see the file head).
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
            // [D] MAME `iwm.cpp:129 @ mame0289`:
            //   (m_status & 0x7f) | ((!m_floppy || m_floppy->wpt_r()) ? 0x80 : 0)
            // For a 3.5" Sony the bit is the SENSE line of the selected
            // register (Sony35Drive::senseR: /WPT, /TRACK0, /INSERTED...).
            // With NO selected floppy it reads HIGH. DiskIICard keeps disk_
            // attached for good, so disk_ is gated on devsel != 0: the //c+
            // boot drive-scan polls status with devsel=0 and would wait
            // forever on a writable disk's 0 ($F0FF BPL loop, no boot).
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
        // 5.25" (disk_): NO flux write-back from this device — ever. On the
        // //c+ Memory::memWrite feeds $C0Ex to ioWriteIWM AND to the slot-6
        // DiskIICard, whose LSS is the 5.25" write authority: flux from both
        // would write every sector twice. The write handshake (whd_,
        // MODE_WRITE) still runs, for the firmware's probes.
        if (sony_) {
            // 3.5": no other controller sees these accesses. writeFlux
            // decodes complete sectors back into the Disk35Image, and
            // enforces write protection itself.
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
            // would quantise each stamp onto the medium's 14.62-tick cell grid
            // and drop every ~84th bit.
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
    // [D] MAME `iwm.cpp:173-294 @ mame0289 control`.
    sync(now_);
    if (offset < 8) {
        // Phases (offset 0..7 → phase bits 0..3, even=clear odd=set), sent to
        // the 3.5" drive as its CA0/CA1/CA2/LSTRB bus. The 5.25" head stepper
        // is DiskIICard's. [D] MAME `iwm.cpp:177-182 @ mame0289`.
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
            // [D] MAME `iwm.cpp:194-195 @ mame0289`: `m_floppy->mon_w(false)`.
            notifyMonW(false);
        }
    } else if (active_ == MODE_ACTIVE) {
        flushWrite();
        const int delay = iwmDisableCycles(mode_);
        if (!delay) {
            // Timer mode: drop immediately to idle (MAME line 226-234).
            writeClockStop();
            active_   = MODE_IDLE;
            rw_       = MODE_IDLE;
            rwState_  = S_IDLE;
            status_  &= ~0x20;
            whd_     &= ~0x40;
            notifyMonW(true);
        } else {
            // The rev B counts differ from the MAME deadline (IWMDriveTimer.h).
            // [D] MAME `iwm.cpp:235-239 @ mame0289` schedules an emu_timer for
            // `cycles_to_time(8388608)` and fires `m_devsel_cb`
            // with the current drive number BEFORE the timer
            // fires (so the host hub can recalc the active device
            // while the motor coasts). mon_w(true) comes when the
            // deadline expires (see sync()), NOT here.
            fireDevsel(static_cast<uint8_t>(
                (control_ & 0x20) ? 2 : 1));
            active_         = MODE_DELAY;
            delayDeadline_  = now_ + static_cast<uint64_t>(delay);   // stock time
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
                // The splice pins the bit cell where a WOZ re-master should
                // start writing (Applesauce, round-trip parity). POM2's
                // `setWriteSplice` is a stub (DiskImage.h: WOZ1's splice
                // point, TRK +6650). 3.5" images carry no splice position.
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

    // Steady-state devsel update (MAME line 243-247), e.g. a SEL bit flip
    // while still spinning.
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
    // write then clears a byte nobody has read. An odd read selects the
    // register but drives nothing (drivesBus): nobody read it either. `14` is
    // in IWM ticks, the FSM's unit. [A] UncleBernie, Applefritter node 33721 #43 and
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

// The windows below are in IWM ticks, unscaled ([D] A2BUS_7M ≈ 7.16 MHz on
// the //c / //c+: MAME `apple2e.cpp:5320` @ mame0289). Never divide them down
// to CPU cycles: 14/16 would collapse to 2 and 7/8 to 1, and no edge could be
// placed inside a 14.62-tick Sony cell.

uint64_t IWMDevice::halfWindowSize() const
{
    // [B] Apple IWM spec rev 19 p. 4 (page image): the first read window
    // starts at 7 or 8 clocks. A slow clock spans two FCLK. This gives
    // the four FCLK cases below. The Q3 branch is separate.
    // [D] MAME `iwm.cpp:335-347 @ mame0289 half_window_size`, VERBATIM.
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
    // [B] IWM spec rev 19 p. 4 (page image): "window is 28 clks" (slow 7M), 14
    // (fast 7M), 16 (fast 8M); row 0x10 below. [D] The Q3 rows: MAME
    // `iwm.cpp:349-361 @ mame0289 window_size`, which agrees on all but 0x10.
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
        // MAME `iwm.cpp:358 @ mame0289`: 16. The //c, //c+ and Liron
        // firmware never select mode bits 4+3 together, so the corpus cannot
        // show an error here ([C] the UniDisk 3.5's own ROM does, $1F at
        // $E58A, on the drive's IWM).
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
    // "no medium / motor off" refusal lives (floppy.cpp:1261-1279 @ 7870bf4b4a). Without it a
    // step between the last flux and the flush writes the previous track's
    // bits onto the new one.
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
    // `from` and the return value are IWM ticks, converted at each backend's
    // own boundary:
    //  * 3.5" Sony: `Sony35Drive` speaks ticks too; only the revolution
    //    anchor, latched from the CPU-cycle clock, is scaled.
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
        // Strictly after `from`, which the halving can round back onto it.
        for (int64_t t = disk_->getNextTransition(qt_, fromLss); t != DiskImage::kFluxNever;
             t = disk_->getNextTransition(qt_, t)) {
            const int64_t tick = (t * POM2_IWM_TICKS_PER_CPU_CYCLE) / 2;
            if (tick > from) return tick;
        }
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
    // Deterministic LCG keyed on the window index: reproducible, and it
    // straddles windows so rsh_ mixes 1s and 0s and reaches 0x80 in a few.
    uint64_t s = static_cast<uint64_t>(from) / w;
    s = s * 6364136223846793005ULL + 1442695040888963407ULL;
    const int64_t span = static_cast<int64_t>(w + 1 + ((s >> 33) % (2 * w + 1)));
    return from + span;
}

void IWMDevice::sync(uint64_t nowCycles)
{
    // [D] MAME `iwm.cpp:387-543 @ mame0289 sync`, the read/write state-machine
    // walker; the divergences are noted where they occur.

    // Drive-disable delay drain ([D] MAME `iwm.cpp:83-97 @ mame0289
    // update_timer_tick`, same order, lines 86-95). The deadline is stock
    // time like every stamp here: tick() converts the CPU's cycles to the
    // crystal's before they reach sync().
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
    // Bound the catch-up (see kMaxSyncCatchUpTicks): the cells skipped are
    // ones nobody was reading. `nextStateChange_` must move too: left at 0
    // under a state other than S_IDLE, the window it closes puts `lastSync_`
    // back at the start of time and the whole timeline is walked after all.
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
            // -1: an edge on the very tick a call starts at still counts, like one on
            // the tick a window starts at. A 1 is 7-20, 21-34... FCLK from the last
            // edge (fast 7M; 8-23, 24-39 in fast 8M, both doubled in slow): [B] IWM
            // spec rev 19 p. 4, table, and US 4,742,448 col. 7 (page images).
            int64_t nextFluxChange = -1;
            while (nextSync > lastSync_) {
                if (nextFluxChange < static_cast<int64_t>(lastSync_)) {
                    // [D] MAME iwm.cpp:402 @ mame0289 (and master) asks for
                    // the first transition after `m_last_sync+1` — an
                    // attotime, so it skips only a flux in the open tick after
                    // the last sync. Deliberate divergence: POM2's backends
                    // return whole ticks, floored, so the same +1 here would
                    // DROP a flux landing exactly one tick past the last sync
                    // point, a 1 read as a 0 about once every 35 bytes
                    // (`lastSync_` parks on the caller's poll boundary, often
                    // one tick short). Pinned by sony35_iwm_read_path.
                    nextFluxChange = nextTransition(static_cast<int64_t>(lastSync_) - 1);
                    if (nextFluxChange < static_cast<int64_t>(lastSync_)) {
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
                        // in slow 7M.
                        // [B] Rev B ignores an edge closer than 5 FCLK (fast 7M),
                        // 6 (fast 8M), 10 or 12 (slow), plus one FCLK of doubt, two
                        // in slow (Apple 343S0061-A, 1988, sheet 53, page image).
                        // This FSM ignores edges for the whole half window,
                        // 7/8/14/16: longer. [A] On rev A such an edge
                        // shifts a 1 and opens a window of its own, down to 6 FCLK in
                        // slow 7M (same thread, #14 and #16): not modelled. [F] Rev B
                        // between its filter and the half window: #41 says close pulses
                        // "just get ignored", with no distance. Settled by: two pulses
                        // 11 to 13 FCLK apart in slow 7M on a rev B.
                        const uint64_t endw = nextStateChange_ +
                            (rwState_ == SR_WINDOW_EDGE_0 ? windowSize() : halfWindowSize());
                        if (rwState_ == SR_WINDOW_EDGE_0 &&
                            static_cast<int64_t>(endw) > nextFluxChange &&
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
                            // Underrun. Warn only after a dataW in this
                            // MODE_WRITE (see writeDataLoaded_: firmware probes
                            // Q7=1 with no intent to write) and with a Sony
                            // selected (the 5.25" path and SmartPort probes run
                            // this FSM as a shadow), and once, as a guest may
                            // retry forever.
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
                            // Here, not at the next access as [D] MAME: [B] IWM spec p. 3,
                            // /WRREQ goes off at an underrun; US 4,742,448 col. 10,
                            // "before the next transition of WRDATA occurs". [A] A real
                            // Liron holds /WRREQ 878.8 us: half a cell and 224 cells.
                            flushWrite(lastSync_);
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
// 'IWM1' held the state-machine timestamps in CPU cycles, 'IWM2' in IWM ticks
// (seven per CPU cycle, CpuClock.h). The loader accepts both and scales: v1
// stamps taken verbatim would park the walker seven times too early and freeze
// the device until emulated time caught up.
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

    // v1.1 tail, optional to the loader: the CA0-CA2/LSTRB phase lines and
    // the write-underrun-warn latch. Without the phases, the LSTRB after a
    // rewind mid-3.5"-command-strobe decodes the wrong Sony register.
    putU8(phases_);
    putU8(writeDataLoaded_ ? 1 : 0);
    // v1.2 tail: the CPU count `now_` was last converted from (tick()). A
    // restore without it re-anchors on the next tick and drops the span
    // since the last one; under an accelerator `now_` is not the CPU's count
    // and that span cannot be re-derived.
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
    // half-restored, its timestamps a mix of two points in time.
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
    // `lastSync_` and `now_` are absolute stamps on the SAME clock, at most
    // one video frame apart whenever the device is not MODE_IDLE (`tick()`
    // runs every frame, and every rw_ arm parks `lastSync_` on `nextSync`). A
    // wider gap is a crafted blob or one mixing two timelines, and `sync()`
    // would walk it under `stateMutex` (kMaxSyncCatchUpTicks). One revolution of
    // slack is ~12 frames. Rejected, not clamped: false ⇒ device untouched.
    //
    // The three mode words: a value outside the enum leaves the FSM in a
    // state no arm handles and no access can leave.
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
    // `revStart35_` is stored raw in CPU cycles, then scaled as int64_t on the
    // 3.5" read AND write paths (nextTransition / flushWrite): unchecked, a
    // crafted blob reaches signed overflow. It is never ahead of `now_`.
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

    // Re-synchronise the host side: the hub, Sony drives and MIG mirrors are
    // not in this blob and still hold their live state. Fired directly, as
    // fireDevsel stays silent when the restored value equals the live one.
    const bool wasRestoring = restoring_;
    restoring_ = true;
    if (phasesCb_) phasesCb_(phases_);
    if (devselCb_) devselCb_(devsel_);
    restoring_ = wasRestoring;
    // Then put the revolution anchor back: those callbacks reach a controller
    // that points the IWM at a drive (`LironCard::onDevsel` -> `retargetIwm`,
    // `SmartPortHub::retarget`), and a live `setSony35` re-anchors it to
    // `now_`. Lost, a rewind mid-read resumes at the wrong angle and the
    // firmware decodes a torn sector.
    revStart35_ = revV;
    return true;
}

}  // namespace pom2

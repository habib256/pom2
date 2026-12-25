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

// IWMDevice — port of MAME's `src/devices/machine/iwm.{h,cpp}` (Apple
// Integrated Wozniak Machine, the floppy disk controller in the //c,
// //c+, Mac 128/512/Plus/SE/Classic, and IIgs). The IWM is a
// successor to the Disk II wozfdc and extends it with:
//
//   * A mode register selectable from CPU (timing presets, sync mode,
//     bit-cell width)
//   * Three additional read-side registers (status, write-handshake,
//     "almost-always 0xFF") selected by the Q6/Q7 control bits
//   * A bit-cell-accurate read/write state machine that walks the
//     flux transition stream from the disk image instead of the
//     32-cycle nibble gate of the original Disk II.
//
// The //c+ alt firmware (bank 1, see DEV.md § Storage) drives this
// controller for its Sony 3.5" drives (internal and on the rear port); the
// 5.25" data path stays DiskIICard's, which keeps its own IWM mode and
// handshake shadows. The Liron, the Apple II 3.5 Disk Controller Card and
// the UniDisk 3.5's own processor each run one more instance.
//
// Why a separate device rather than expanding `DiskIICard`?
//   * The IWM state machine is genuinely different from the Disk II
//     LSS (P6 PROM) — different timing, different mode dispatch,
//     flux instead of nibbles. Trying to overlay it on the existing
//     LSS path would tangle two state machines that share no edges.
//   * MAME models the IWM as a standalone device that plugs into the
//     Apple II main board; mirroring that structure makes the port
//     line-for-line traceable to `mame/src/devices/machine/iwm.cpp`.
//   * Wiring this device behind the //c+ profile's $C0E0-$C0EF slot
//     mux (the equivalent of [D] MAME `apple2e.cpp:2850-2853 @ mame0289` where
//     `m_isiicplus && slot == 6` routes to `m_iwm`) is a thin shim
//     that doesn't disturb the II / II+ / //e Disk II path.
//
// Time model: callers pass CPU cycles; the state machine runs in IWM
// ticks of the 7.16 MHz FCLK, POM2_IWM_TICKS_PER_CPU_CYCLE (7) per CPU
// cycle, so MAME's window constants are used unscaled. MAME also gives
// every //c-class IWM a Q3 clock (`q3_clock = 1021800*2`: [D]
// `apple2e.cpp:5320` @ mame0289 for the //c Plus, `a2iwm.cpp:42` for the
// 32 KB //c) and switches to it for synchronous-mode writes; POM2 does
// not model Q3 (q3Clock_ stays 0) and keeps FCLK timing there — 28 FCLK
// ticks and 8 Q3 ticks are the same 3.9 us cell.
// [B] IWM Specification rev 19 (1982-09-24) p. 4 (OCR): data written to
// the IWM is clocked on "the logical OR of Q3 and /DEV … [in] asynchronous
// mode the Q3 input may be tied low"; p. 11 note 7: the Q3 timings "apply
// to the synchronous mode only". So Q3 matters only to synchronous-mode
// writes, the one place POM2 substitutes FCLK.

#ifndef POM2_IWM_DEVICE_H
#define POM2_IWM_DEVICE_H

#include "DiskImage.h"

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace pom2 {

class Sony35Drive;

class IWMDevice
{
public:
    /// Host callback shapes — [D] MAME `applefdintf.h:31-37` @ mame0289, `phases_cb`
    /// / `sel35_cb` / `devsel_cb`. Wired by EmulationController (via the
    /// SmartPort hub) so the active 3.5" Sony drive receives phase
    /// strobes and the active drive can be reselected when SEL bit
    /// flips. Each may be left nullptr; the IWM behaves as if the host
    /// didn't connect that pin.
    using PhasesCb = std::function<void(uint8_t phases)>;
    using DevselCb = std::function<void(uint8_t devsel)>;
    using Sel35Cb  = std::function<void(bool sel35)>;

    IWMDevice();

    /// Power-on reset. Mirrors [D] MAME `iwm_device::device_reset` (iwm.cpp:59-81 @ mame0289).
    void reset();

    /// CPU access at $C0E0-$C0EF. `offset` is the low nibble (0..15).
    /// The single-arg `read` matches MAME `iwm_device::read(offs_t)`;
    /// `write` matches `iwm_device::write(offs_t, u8)`.
    /// Both call `sync()` internally if a `nowCycles` was previously
    /// established via `tick(nowCycles)`.
    uint8_t read (uint8_t offset);
    void    write(uint8_t offset, uint8_t data);

    /// Whether a READ at `offset` drives the data bus. [B] IWM spec rev 19
    /// p. 5 (page image): A0 is "Also the /READ input. A low on this input
    /// enables the IWM to send the register selected by the state onto the
    /// data bus"; p. 7: "Other registers are read during any operation in
    /// which A0 is a zero." [B] Apple, "IWM: Some Undocumented Features"
    /// (1984-04-10) p. 2 (page image): "the load must be from a bit clearing
    /// location, such as L6CLR, for valid data to be loaded". An odd read still moves the state bit (`read`
    /// runs it, and returns the register as [D] MAME iwm.cpp:122-135 @
    /// mame0289 does); the caller on the Apple II bus answers its floating
    /// bus instead (Memory's //c-class path, LironCard, IIcExternalSmartPort).
    static constexpr bool drivesBus(uint8_t offset) { return (offset & 1) == 0; }

    /// Associate the IWM with a backing 5.25" disk image and its
    /// currently-selected quarter-track. Mirrors [D] MAME
    /// `iwm_device::set_floppy` (iwm.cpp:99-115 @ mame0289) — POM2 splits the two
    /// floppy form factors into separate overloads because the flux-
    /// source backends speak different APIs (`DiskImage` for 5.25",
    /// `Sony35Drive` for 3.5"). Setting one clears the other.
    void setFloppy(DiskImage* disk, int qt);
    DiskImage* getFloppy() const { return disk_; }
    void       setQuarterTrack(int qt) { qt_ = qt; }

    /// 3.5" Sony drive variant. Called by `SmartPortHub::recalcActiveDevice`
    /// after [D] MAME `apple2e.cpp:743-784 @ mame0289 recalc_active_device` resolves
    /// the active floppy to one of the two Sony 3.5" drives. Passing
    /// nullptr returns the IWM to the 5.25" path.
    void setSony35(class Sony35Drive* drive);
    /// Detach the 3.5" drive WITHOUT touching the 5.25" binding.
    /// MAME ends `recalc_active_device` with an unconditional
    /// `m_iwm->set_floppy(m_cur_floppy)`, nullptr included; POM2 splits the
    /// two form factors across two setters, so the hub had no way to say
    /// "no 3.5" drive is selected" — `setSony35(nullptr)` would also drop
    /// `disk_`, which DiskIICard owns. Without this the IWM kept the LAST
    /// Sony attached while the hub routed to a 5.25" drive (or to nothing),
    /// and `flushWrite` spliced the burst into that drive's cells.
    void releaseSony35();
    Sony35Drive* getSony35() const { return sony_; }

    /// Advance the internal state machine up to the current CPU cycle
    /// timestamp. Mirrors [D] MAME `iwm_device::sync` (iwm.cpp:387 @ mame0289). The
    /// caller must invoke this on every $C0Ex access AND periodically
    /// during long idle stretches (the MAME timer fires once per
    /// `update_timer_tick` interval = 8 388 608 ticks of the 7.16 MHz
    /// FCLK, ~1.17 s).
    void sync(uint64_t nowCycles);

    /// Refresh the "now" cycle and also run the state machine to that
    /// timestamp. Cheap when the IWM is fully idle (the `!active_`
    /// early-out in `sync` covers it). EmulationController calls this
    /// once per video frame so the 1-emulated-second drive-disable
    /// timer drain fires even when the //c+ alt firmware stops
    /// poking $C0Ex between disk operations.
    /// `cpuCycles`: the CPU's counter. The IWM keeps the CRYSTAL's time:
    /// each CPU span is converted (setStockSpan), so the bit-cell walker,
    /// the platter's position and the drive-disable delay run at the 7M
    /// clock whatever an accelerator does, in both directions. Fed CPU
    /// cycles directly, the //c+'s 4 MHz walked the disk 3.9x fast once its
    /// slot-6 slow window lapsed (bug hunt 2026-12-09); a Zip set BELOW the
    /// stock clock ($C05D = $84, 0.6667 MHz) made the 1 s drive-disable
    /// delay last 1.5 s until the crystal's time was also allowed to run
    /// ahead of the CPU's (2026-12-22). Exactly the CPU counter without one.
    void tick(uint64_t cpuCycles)
    {
        // `now_` is the CPU's count minus the cycles an accelerator ran past
        // the crystal (`lostCycles_`), or plus the crystal's cycles a CPU
        // slower than it did not count (`gainedCycles_`) — both grown only
        // over CPU time not seen before, netted so at most one is non-zero.
        // Callers tick slightly out of order — an access stamped inside an
        // instruction, then the frame's tick at its start — so the clock
        // follows the CPU back and forth exactly as it always did with no
        // accelerator; counting each step forward again drifted (bug hunt
        // 2026-12-10: the //c corpus titles changed).
        if (!cpuAnchored_) {
            lastCpu_ = cpuCycles;
            cpuAnchored_ = true;
        } else if (cpuCycles > lastCpu_) {
            if (stockSpan_) {
                const uint64_t span  = cpuCycles - lastCpu_;
                const uint64_t stock = stockSpan_(lastCpu_, cpuCycles);
                if (stock < span)      runAhead(lostCycles_, gainedCycles_, span - stock);
                else if (stock > span) runAhead(gainedCycles_, lostCycles_, stock - span);
            }
            lastCpu_ = cpuCycles;
        }
        if (gainedCycles_ != 0)
            now_ = cpuCycles > UINT64_MAX - gainedCycles_ ? UINT64_MAX : cpuCycles + gainedCycles_;
        else
            now_ = cpuCycles > lostCycles_ ? cpuCycles - lostCycles_ : 0;
        sync(now_);
    }

    /// True iff the IWM is currently in MODE_ACTIVE (motor enabled +
    /// drive engaged). Read by UniDiskProcessor (its receive gate and the
    /// gate array's status bit); DiskIICard asks `!isIdle()` (its live-reload
    /// guard).
    bool isActive() const { return active_ == MODE_ACTIVE; }
    bool isIdle()   const { return active_ == MODE_IDLE; }

    /// While set, a data-register write is taken by an external SmartPort
    /// bus responder instead of the shifter: the access still moves Q6/Q7
    /// and the enable, so the chip's control state stays live, but no byte
    /// enters the write path — and so no "write underrun" is ever raised
    /// for traffic that was never meant for a disk. See SmartPortBusDevice.
    void setBusCapture(bool on) { busCapture_ = on; }

    /// Current cycle counter snapshot — last `tick()` value. Exposed so
    /// the SmartPort hub can stamp Sony 3.5" mechanical-sound events
    /// (head step, motor on/off) with an emulated-CPU timestamp the
    /// FloppySoundDevice can measure cadence against. Same role as
    /// `DiskIICard::cpuCycleTotal` on the 5.25" side.
    uint64_t emuCycles() const { return now_; }   ///< the IWM's (crystal) time, see tick

    /// Stock-clock cycles in a CPU span (Memory::stockCyclesBetween): fewer
    /// than the span above the stock clock, more below it. The drive-disable
    /// delay is 8388608 ticks of the 7M crystal; under the //c+ 4 MHz it was
    /// counted in CPU cycles and ran out about 4x early once the slot-6 slow
    /// window lapsed. Unset = no accelerator. The span is truncated to whole
    /// cycles, call by call, with no remainder kept: a tick every few CPU
    /// cycles (a $C0Ex polling loop with the slot's slow-down off) drops a
    /// fraction of a crystal cycle each time, so the crystal's time runs a
    /// little slow, above stock and below it alike.
    using StockSpanFn = std::function<uint64_t(uint64_t from, uint64_t to)>;
    void setStockSpan(StockSpanFn fn) { stockSpan_ = std::move(fn); }

    // ─── Snapshot / rewind ───────────────────────────────────────────────
    /// Serialize the IWM's registers, state machine and — critically —
    /// its **emuCycles timestamps**. Every one of `now_`, `lastSync_`,
    /// `nextStateChange_`, `syncUpdate_`, `asyncUpdate_`, `revStart35_`,
    /// `fluxWriteStart_` and `delayDeadline_` is an absolute crystal-time
    /// stamp. Leaving them out of the snapshot meant a rewind rolled the
    /// machine's `cycleCounter` backwards while the IWM kept its old,
    /// larger `lastSync_`; `sync()`'s `while (nextSync > lastSync_)` walker
    /// then did nothing and the IWM sat **frozen until emulated time
    /// caught back up** to where it had been. Reachable on every //c-class
    /// profile: `ioReadIWM` ticks the IWM on each $C0E0-$C0EF access even
    /// in shadow mode, where the 5.25" data itself comes from DiskIICard.
    ///
    /// `fluxWrite_` is 64 K entries (512 KB) for MAME parity, but only the
    /// first `fluxWriteCount_` are live — usually zero. Only those are
    /// written, or a single rewind ring would cost hundreds of megabytes.
    void appendSnapshotState(std::vector<uint8_t>& out) const;
    /// Returns false (and leaves the device untouched) on a truncated or
    /// unrecognised blob. `disk_`, `sony_` and the callbacks are host
    /// wiring — never serialized, re-installed by the caller.
    /// commit=false validates the complete blob without changing state or
    /// publishing wiring callbacks, for owners with nested snapshot sections.
    bool loadSnapshotState(const uint8_t* data, size_t n, bool commit = true);
    /// While set, `setSony35` / `setFloppy` / `releaseSony35` only REBIND:
    /// no sync, no flush of the write window, no revolution re-anchor, no
    /// motor edge. A restore re-points the IWM at the drive the blob names,
    /// and that is not a wiring event — flushing there wrote the restored
    /// in-flight window into the drive and emptied it (bug hunt 2026-09-16,
    /// `card_snapshot_catalog`). `loadSnapshotState` sets it around its own
    /// callbacks; a controller that retargets after the load holds it too: the
    /// Liron across its whole restore, the Disk II around its last re-point,
    /// where it puts back the value it found (`restoring`: its session
    /// restore already holds the flag).
    void setRestoring(bool on) { restoring_ = on; }
    bool restoring() const { return restoring_; }

    /// Wire the MAME-style callbacks. `EmulationController` installs
    /// these once at construction; tests may install their own.
    void setPhasesCallback(PhasesCb cb) { phasesCb_ = std::move(cb); }
    void setDevselCallback(DevselCb cb) { devselCb_ = std::move(cb); }
    void setSel35Callback (Sel35Cb  cb) { sel35Cb_  = std::move(cb); }

    /// SEL bit (m_control bit 5) exposed to the host so 3.5" drives
    /// can fold it into their register-select bus. Mirrors MAME
    /// `iwm_device::sel_w` query (it lives inside `control` there;
    /// here we expose the snapshot for `Sony35Drive::setSel`).
    bool sel() const { return (control_ & 0x20) != 0; }

    /// 4-bit phase register snapshot (m_phases in MAME). Bits 0..3 =
    /// CA0/CA1/CA2/LSTRB on a 3.5" Sony drive.
    uint8_t phases() const { return phases_; }
    /// The drive-enable lines as last driven (0 none, 1 or 2).
    uint8_t devsel() const { return devsel_; }

    // Register accessors for inspectors / save state (`m_data`,
    // `m_mode`, etc. in MAME).
    uint8_t mode()    const { return mode_; }
    uint8_t status()  const { return status_; }
    uint8_t whd()     const { return whd_; }
    uint8_t control() const { return control_; }
    uint8_t data()    const { return data_; }

    /// The bit-cell window table [D] MAME selects on mode bits 4-3
    /// (`iwm.cpp:335-361 @ mame0289 window_size` / `half_window_size`), in IWM ticks.
    /// Pure functions of `mode_` + the Q3 clock flag. Public so the smoke
    /// test can diff all four rows against upstream: a slip in a row Apple
    /// firmware never selects (0x18 carried 18 instead of 16 until the
    /// 2026-09-07 audit) is invisible from every other angle.
    uint64_t windowSize()     const;                        // [D] MAME iwm.cpp:349 @ mame0289
    uint64_t halfWindowSize() const;                        // [D] MAME iwm.cpp:335 @ mame0289

private:
    // [D] MAME `iwm.h:44-48 @ mame0289` — active modes (m_active) and r/w modes
    // (m_rw) packed into one enum with a partition.
    enum {
        MODE_IDLE,                    // m_active = idle  OR  m_rw = idle
        MODE_ACTIVE, MODE_DELAY,      // m_active sub-states
        MODE_READ,   MODE_WRITE,      // m_rw sub-states
    };

    // [D] MAME `iwm.h:51-59 @ mame0289` — state-machine states for the bit-cell
    // window walker. Used by both read (SR_*) and write (SW_*) paths.
    enum {
        S_IDLE,
        SR_WINDOW_EDGE_0,
        SR_WINDOW_EDGE_1,
        SW_WINDOW_LOAD,
        SW_WINDOW_MIDDLE,
        SW_WINDOW_END,
        SW_UNDERRUN,
    };

    DiskImage*    disk_  = nullptr;
    Sony35Drive*  sony_  = nullptr;
    int           qt_    = 0;        // active quarter-track (5.25")
    uint64_t      now_   = 0;        // last `tick()` timestamp

    /// The SEED of the 3.5" revolution anchor: the cycle the IWM attached
    /// the current Sony at. The anchor itself is the drive's
    /// (`Sony35Drive::revolutionAnchor`, taken at spin-up and kept across a
    /// deselect); this value is used only by a drive that has none yet, and
    /// by a mechanism restored from a build that did not save one — which
    /// is why it still travels in the IWM's snapshot. MAME tracks the anchor
    /// in `floppy_image_device::m_revolution_start_time`.
    uint64_t      revStart35_ = 0;

    // Time-tracking state (IWM ticks, seven per CPU cycle). Mirrors MAME's
    // `m_last_sync`, `m_next_state_change`, `m_sync_update`,
    // `m_async_update`, `m_flux_write_start`.
    uint64_t lastSync_         = 0;
    uint64_t nextStateChange_  = 0;
    uint64_t syncUpdate_       = 0;
    uint64_t asyncUpdate_      = 0;
    uint64_t fluxWriteStart_   = 0;

    // Write buffer. MAME uses `std::array<u64, 65536> m_flux_write` — a
    // 64 K-entry window so the IWM can stash an entire track's worth
    // of flux events before the host code calls `flush_write`. POM2
    // reuses the same upper bound for parity.
    std::array<uint64_t, 65536> fluxWrite_{};
    uint32_t                    fluxWriteCount_ = 0;

    // Q3 clock support. [D] MAME gives every //c-class IWM a 2.04 MHz Q3
    // (apple2e.cpp:5320 @ mame0289); POM2 does not model it and leaves
    // this at 0, so `q3ClockActive_` stays false (the field travels in
    // the snapshot only).
    uint32_t q3Clock_       = 0;
    bool     q3ClockActive_ = false;

    // Drive-disable delay deadline (CPU cycle). [D] MAME schedules an
    // `emu_timer` for `cycles_to_time(8388608)` when the motor enable
    // bit drops in non-timer mode (`iwm.cpp:235-239 @ mame0289`); the timer's
    // expiry runs `update_timer_tick` (iwm.cpp:83-97 @ mame0289) which:
    //   * flushes any pending write events
    //   * drops m_active = MODE_IDLE
    //   * clears m_status bit 5 and m_whd bit 6
    //   * deasserts m_floppy->mon_w
    // POM2 doesn't run a real timer; instead `sync(now)` checks this
    // deadline on every entry and runs the same drain when reached.
    // EmulationController also calls `tick(now)` once per video frame
    // so the drain fires even if no further $C0Ex accesses arrive.
    // Zero means "no delay pending" (active is ACTIVE or IDLE).
    uint64_t delayDeadline_ = 0;
    StockSpanFn stockSpan_;
    /// The CPU count tick() last converted from, and the offsets between the
    /// CPU's count and the crystal's. Snapshotted (the v1.2 tail, and the
    /// v1.3 one for `gainedCycles_`); a blob without them re-anchors on the
    /// next tick (cpuAnchored_), with no span added.
    uint64_t lastCpu_ = 0;          // the furthest CPU count seen (tick())
    uint64_t lostCycles_ = 0;       // CPU cycles an accelerator ran past the crystal
    uint64_t gainedCycles_ = 0;     // crystal cycles a CPU below stock did not count
    bool     cpuAnchored_ = false;
    /// Add `d` to one offset, taking it from the other one first: a CPU
    /// that runs fast, then slow, ends with the net difference only.
    static void runAhead(uint64_t& grow, uint64_t& shrink, uint64_t d)
    {
        if (shrink >= d) { shrink -= d; return; }
        d -= shrink;
        shrink = 0;
        grow = grow > UINT64_MAX - d ? UINT64_MAX : grow + d;
    }

    // Mode / read-or-write / state-machine state.
    bool restoring_ = false;   // see setRestoring
    int active_  = MODE_IDLE;
    int rw_      = MODE_IDLE;
    int rwState_ = S_IDLE;

    // Register set ([D] MAME `iwm.h:69-71 @ mame0289`).
    uint8_t data_      = 0x00;
    uint8_t whd_       = 0xBF;        // cold value, [D] MAME iwm.cpp:69 @ mame0289
    uint8_t mode_      = 0x00;
    uint8_t status_    = 0x00;
    uint8_t control_   = 0x00;
    bool    busCapture_ = false;
    uint8_t rwBitCount_ = 0;
    uint8_t rsh_       = 0x00;
    uint8_t wsh_       = 0x00;
    uint8_t devsel_    = 0;
    uint8_t phases_    = 0;

    // Set by dataW() when the CPU loads a fresh byte while we are in
    // MODE_WRITE. Cleared on every MODE_WRITE entry. Lets the FSM tell
    // a real mid-write underrun (CPU was loading bytes then ran out)
    // apart from the spurious-on-entry case where the firmware probes
    // the IWM in write mode without intending to write — the latter
    // would otherwise fire warn() on every boot/media-change because
    // whd_'s cold value (0xBF) has bit 7 set.
    bool    writeDataLoaded_ = false;
    // Diagnostic only. Count bytes actually shifted after the Sony GCR
    // data mark, so a normal end of field can be distinguished from starvation.
    uint32_t writeTail_ = 0;
    int gcrFieldBytes_ = -1;

    /// Host callbacks — set by the SmartPort hub. Lazy nullptr-check
    /// at fire site keeps the hot path branch-free when unwired (the
    /// SmartPort hub is only attached on //c+ profiles).
    PhasesCb phasesCb_;
    DevselCb devselCb_;
    Sel35Cb  sel35Cb_;

    // ── Internal helpers (MAME line refs in the .cpp port) ──────────

    void controlAccess(int offset, uint8_t data, bool isRead = false);
    void modeW (uint8_t data);
    void dataW (uint8_t data);
    void flushWrite(uint64_t when = 0);
    void writeClockStart();
    void writeClockStop();

    /// Propagate the IWM's enable line to the active floppy
    /// (`m_floppy->mon_w(motorOff)` in MAME). For 5.25" `DiskImage*`
    /// this is a no-op — DiskIICard owns the 5.25" motor + audio +
    /// spin-down delay. For a 3.5" `Sony35Drive*` it is the drive's /ENBL:
    /// `Sony35Drive::monW(true)` presets its latches (motor off, /DIRTN
    /// zero); its motor otherwise follows the MotorOn / MotorOff strobes.
    /// `motorOff` follows MAME's polarity: true = enable dropped.
    void notifyMonW(bool motorOff);

    /// Fire the host devsel callback with `value`. Cached so we only
    /// fire the callback when devsel transitions. MAME-faithful
    /// timing requires firing at three extra moments POM2 originally
    /// missed: device_reset (cb(0)), MODE_DELAY entry in non-timer
    /// mode (cb(1 or 2)), and update_timer_tick exit (cb(0)).
    void fireDevsel(uint8_t value);

    bool     isSync() const { return !(mode_ & 0x02); }     // [D] MAME iwm.cpp:330 @ mame0289
    uint64_t readRegisterUpdateDelay() const;               // [D] MAME iwm.cpp:363 @ mame0289

    // POM2-specific: fetch the next flux transition cycle from the
    // backing disk image. `from` is exclusive (we want a transition
    // strictly after `from`). Falls back to noiseTransition() when no
    // real media transition is pending so an empty spinning drive still
    // feeds the read SR (see noiseTransition).
    int64_t nextTransition(int64_t from) const;

    // Synthesize a noise-flux transition for an empty/unformatted track so
    // the firmware boot read-loop keeps assembling garbage bytes (byte-ready
    // asserts) instead of spinning forever. Deterministic in `from`.
    int64_t noiseTransition(int64_t from) const;
};

}  // namespace pom2

#endif // POM2_IWM_DEVICE_H

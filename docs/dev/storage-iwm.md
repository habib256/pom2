# IWM (`IWMDevice`)

How POM2's IWM works, where it departs from MAME and on what evidence, and how
it is wired into the //c+.

Files: `src/IWMDevice.{h,cpp}`, `src/CpuClock.h`, `src/SmartPortHub.{h,cpp}`,
`src/MemoryProfile_IIcClass.cpp`, `src/DiskIICard.cpp`. The Sony mechanism under
it: [storage-sony35-drive.md](storage-sony35-drive.md). The bus to an intelligent
drive: [storage-smartport-bus.md](storage-smartport-bus.md).

## Model

A port of MAME `machine/iwm.{h,cpp}`, identical to [D] `mame0289` for
`read_register_update_delay`, `mode_w` and, the table below excepted, `data_w`
and the read/write state machines. The write-destination latch (`writeClockStart`
→ `Sony35Drive::writeStart`) is from [D] `c690a9ed43` (2026-08-16), which
mame0289 does not have. It is **not** verbatim, deliberately. Audit and
per-citation verdicts: `docs/archive/parite-iwm-2026-11-01.md`.

State machines: `MODE_IDLE/ACTIVE/DELAY` (`m_active`); `MODE_READ/WRITE`
(`m_rw`); `S_IDLE/SR_WINDOW_EDGE_0/SR_WINDOW_EDGE_1` (read bit walker);
`SW_WINDOW_LOAD/MIDDLE/END/UNDERRUN` (write). Flux comes from
`DiskImage::getNextTransition` (5.25") or `Sony35Drive::nextTransition` (3.5").

### Clock: IWM ticks, not CPU cycles

The IWM is wired to A2BUS_7M on a //c: 7.159 MHz, exactly 7× the 6502. A Sony
cell is 2.02 CPU cycles, too coarse to place a window edge in. The state machine
and `Sony35Drive`'s flux timeline count in `POM2_IWM_TICKS_PER_CPU_CYCLE` (7)
units, so MAME's window constants ([D] `iwm.cpp:335-347 half_window_size`,
`:349-361 window_size` @ mame0289) are verbatim. `writeFlux` / `nextTransition`
take ticks too: read and write must share one timeline, or a write lands on
another cell than the read that verifies it.

| Mode bits 4-3 | Modes | Read window | Use |
|---|---|---|---|
| 01 (7 MHz fast) | `$08-$0F` | 14 ticks, against a Sony cell of 14.62 | every such mode reads a Sony disk; the //c Plus writes `$0F` ([C] bank 1 `$E4FB`) |
| 00 (7 MHz slow) | `$00-$07` | 28 ticks | the 4 µs 5.25" setting |
| 10, 11 (8 MHz) | `$10-$1F` | 32 and 16 by the spec | assume an 8 MHz FCLK; the UniDisk 3.5's (`$1F` for its mechanism, `$17` for its cable) |

### Divergences from MAME

| Point | POM2 | Evidence; MAME |
|---|---|---|
| Q3 | not modelled, FCLK timing throughout: on a motor-off during a synchronous write POM2's timeout counts FCLK ticks | MAME counts Q3 ticks (~4.1 s); it gives every //c-class IWM `q3_clock = 1021800*2` ([D] `apple2e.cpp:5320` @ mame0289 for the //c Plus, `a2iwm.cpp:42` for the 32 KB //c) |
| No flux | amplifier noise (`noiseTransition`) | MAME shifts zeros |
| Catch-up | bounded (`kMaxSyncCatchUpTicks`) | see § Snapshots |
| Flux query | asks from `lastSync_` | MAME asks after `m_last_sync+1` (`iwm.cpp:402` @ mame0289, an attotime there). POM2's backends return whole ticks, floored, and `nextFluxChange` is a local reset on every `sync()` entry: a transition one tick past the last sync point would be lost for good, about once every 35 bytes, fatal for a 700-byte data field |
| Asynchronous data latch | clears 14 FCLK after a DATA READ only; an odd read is none (it drives nothing, below) | [B] IWM spec rev 19 p. 3; MAME arms it on any access (`iwm.cpp:284-285`) |
| Slow-8M read window (bits 4-3 = 10) | 32 ticks | [B] spec p. 4 and p. 2; MAME 36 (`iwm.cpp:357`) |
| First byte of an asynchronous write | loaded half a cell after the write state begins: 7, 8, 14 or 16 FCLK by mode | [B] the spec p. 2 says seven CLK, Apple's IWM notes of 29 Nov 1983 "Eight +/- 1/2" |
| WRDATA | toggles half a cell after that load; each next byte loads as the last cell ends | [B] those notes, sheet 2; [A] 28 FCLK on a real Liron in mode $07; MAME's first flux comes after half of it |
| Underrun | ends the write at the load that found no byte | [B] US 4,742,448 col. 10; MAME ends it at the next access |
| An edge N FCLK after the last is a 1 | for 7-20 (fast 7M), 8-23 (fast 8M), twice that in slow mode, both ends included | [B] spec p. 4 |
| Handshake | a store resets the handshake bit in every asynchronous mode; WHD bit 7 follows mode bit 0 in the synchronous modes only (`IWMDevice::dataW`) | [B] same notes; MAME asks for the latch bit too (`data_w`, `:311-318 @ mame0289`) |
| L7 | starts and ends a write while the disable timer still holds the enable low | [B] spec pp. 7-8 |
| Odd read | drives nothing (A0 is /READ). `IWMDevice::read` still returns the register as MAME does; its callers on the Apple II bus (Memory's //c-class path, `LironCard`, `IIcExternalSmartPort`) answer the floating bus (`IWMDevice::drivesBus`) | [B] pp. 5, 7. The UniDisk 3.5's and the 341-0438-A card's own buses keep the register ([F]) |

Drive-disable timer: [A] [published rev B counts](../audits/sources-research-2026-12-28/README.md#drive-enable-after-motor-off)
of 4,063 FCLK with LATCH set and 8,322,815 with it clear, rounded up to 581 and
1,188,974 stock cycles. [B] US 4,742,448 col. 6 gives a nominal 0.5 ms and IWM
spec rev 19 p. 8 gives 2^23 ± 100 FCLK for the long delay. [F] Recheck both on
rev A and after I/O. [B] On rev A a mode write that clears MOTIM within the
timeout turns the drive back on for the full period (Apple's Protocol Converter
listing, 04-JUN-85, PAGES 32 and 44); not modelled.

Taken from MAME (@ mame0289), pinned `iwm_device_smoke`: `mon_w` propagation
(`:194-195/234/91`, drop old / raise new on motor); the `devsel_cb` extra moments
(`:79/236/92`: `device_reset`, MODE_DELAY entry in non-timer mode,
`update_timer_tick` exit); the `set_write_splice` call site (`:218-220`);
`read_register_update_delay` (`:363-366`).

### No-disk noise

With no media `nextTransition()` would return `INT64_MAX`: the read FSM shifts
only 0-bits, `data_` stays `$00`, bit 7 never rises and the boot's wait-for-byte
loop spins for ever. `noiseTransition()`, a deterministic LCG keyed on the
read-window index, straddles `windowSize()` boundaries so the shift register
emits garbage bytes with bit 7 set. It lets the //c reach "Check Disk Drive." and
the //c+ "UNABLE TO FIND A BOOTABLE DISK ONLINE." at power-on. Pinned
`iic_nodisk_boot_trace_smoke`.

## Wiring

1. `EmulationController` constructs the IWM and hands it to `Memory::setIWM`.
   Reset paths (`hardReset`, `coldBoot`, `bootFromSlot`) call `iwm.reset()`.
2. Memory routes `$C0E0-$C0EF` on the //c+ (`IIcClassProfile::isPlus_`) through
   the IWM ([D] MAME `apple2e.cpp:2850` / `:2887` @ mame0289, gating on
   `m_isiicplus && slot == 6`). In MAME only the ROM 255 `apple2c` keeps
   `A2BUS_DISKIING` at sl6; the 32 KB `apple2c0`/`c3`/`c4` swap in `A2BUS_IWM`
   (`apple2e.cpp:5333-5355` @ mame0289). POM2's plain //c keeps its DiskIICard
   there for every ROM. On the //c+ the slot-6 DiskIICard still observes the
   access (motor sound, turbo, head tracking).
3. `DiskIICard` pushes `setFloppy(image, qt)` from `insertDisk` / `ejectDisk` /
   `selectDrive` / `seekPhaseW`. `nextTransition` queries
   `DiskImage::getNextTransition(qt, from*2/7)` and scales back by 7/2 (flux
   events in LSS cycles, IWM in ticks).
4. `EmulationController::tickFrame()` and the threaded worker loop call
   `IWMDevice::tick(mem.getCycleCounter())` once per video frame, so the
   drive-disable timer drains when the //c+ alt firmware stops poking `$C0Ex`.
5. Callbacks `phasesCb_/devselCb_/sel35Cb_` ([D] MAME
   `applefdintf_device::phases_cb/devsel_cb/sel35_cb`, `applefdintf.h:31-37`
   @ mame0289) are wired by `SmartPortHub::attach`. `nextTransition()` dispatches
   between `DiskImage*` and `Sony35Drive*` via `setFloppy/setSony35`; the `$C0EE`
   WPT bit consults `Sony35Drive::senseR()`.

**One controller per drive class per direction** (selective authority). Even with
`iwmAuthoritative=true` (default) the IWM's byte is returned ONLY while the
SmartPortHub routes to a 3.5" Sony (`hub->active35Selected()`). 5.25" data always
comes from the DiskIICard LSS, and the IWM's `flushWrite` pushes no 5.25" flux.
`Memory::setIWMAuthoritative` or `POM2_IWM_AUTHORITATIVE=0` drops the data path
back to DiskIICard's LSS for an A/B compare; the IWM state advances either way.
Exercised by the `test_iicplus_boot_trace` probe
(`cmake --build build --target probes`; not a ctest).

Two MAME sense rules: status SENSE reads HIGH with no selected drive
(`iwm.cpp:129 @ mame0289`; otherwise the //c+ boot drive-scan spins at `$F0FC`),
and DIR initialises to 0 (`floppy.cpp:290 @ mame0289`). On F12 the controller
drops selection and stops activity.

## Snapshots

Blobs are **`IWM2`** (the FSM stamps are ticks); the loader still takes `IWM1`
and scales.

**A snapshot may not hand the walker an impossible gap.** `sync()` closes the
interval between `lastSync_` and `now_ × 7` **14 ticks at a time**: a blob whose
two timestamps come from different timelines would loop ~10¹¹ times on the CPU
worker inside `loadSnapshotState`, with `stateMutex` held. It is reachable from a
`.pom2snap` three ways: `Memory`'s //c+ IWM section, `LironCard`'s blob and
`IIcExternalSmartPort`'s. Two independent guards (found by `fuzz_snapshot`):

- **The blob is rejected** (`IWMDevice::loadSnapshotState`) when a mode word is
  not an enum value, when a tick count would overflow the
  `× POM2_IWM_TICKS_PER_CPU_CYCLE` conversion, or when the gap exceeds
  `kRevolutionTicks` *while a walking mode is active*. A rejected section fails
  the load; it does not silently zero.
- **The walker is bounded** at `kMaxSyncCatchUpTicks = 4 × kRevolutionTicks` with
  a one-shot warning, so an idle drive re-enabled after minutes cannot hang
  either. Four revolutions is more history than any read needs.

## Diagnostics

- `POM2_TRACE_IWM_SENSE=1` logs `[SENSE]/[STROBE]/[IWMST]/[IWMMODE]` transitions.
- `build/tests/iicplus_boot_probe` boots the full //c+ stack headless
  (`POM2_PROBE_SHADOW=1`, `POM2_PROBE_KEYS='SAVE T~'`). Pinned `iic_plus_boot_write`.
- A 3.5" write underrun is reported once per process, guest retries included; the
  WHD write gate still clears on every occurrence, and host logging changes
  neither the guest state machine nor snapshots. `iwm_underrun_diagnostic` checks
  that the 5.25" shadow FSM and probes with no Sony selected warn of nothing.
- The 5.25" path does not use the Sony disk angle: `iwm_device_smoke`,
  `iic_diskii_no_iwm_conflict`.

## The read path, tested without firmware

`tests/sony35_iwm_read_path_test.cpp` (`sony35_iwm_read_path`) drives
`Disk35Image` blocks → zoned GCR encoder → flux → the IWM window walker → `$C0EC`
polls → `sony35::decodeSectors` → blocks, over five speed zones on both heads.
`POM2_DUMP_GCR=1` prints the per-mode and per-track tables;
`POM2_GCR_CONTROL_ONLY=1` runs only the encoder→decoder control: run it first on
a failure, it says whether the format or the controller broke.

Three traps of such a harness, each giving a false conclusion about the hardware:

- Stepping the head while side 1 is selected silently addresses registers 8-F
  (`regSelect()` is `{ HDSEL, CA2, CA1, CA0 }`): "step" becomes "MFM mode on" and
  the head never moves.
- The mode register is written by an odd-offset write with **both** Q6 and Q7
  set; a sweep that gets that wrong measures mode $00 every time.
- `sync()` only moves forward: a timestamp older than one already reached returns
  an empty stream for the rest of the run.

## Not ported, not examined

- The Q3 fast clock (table above).
- The body of `DiskImage::setWriteSplice` is a stub (WOZ re-master parity); the
  call site is wired.
- MAME `701cae98` (2026-12-15: an external, possibly stretched, Q3 clock for the
  IWM) is not examined yet.

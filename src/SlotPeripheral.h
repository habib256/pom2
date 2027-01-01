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

// SlotPeripheral — abstract interface for cards plugged into the Apple II
// expansion bus (slots 0-7). Each card sees three address windows:
//
//   $C0(8+N)X        16-byte device-select per slot
//                    (slot 1 = $C090-$C09F, ..., slot 7 = $C0F0-$C0FF.
//                     slot 0 = $C080-$C08F, decoded by Memory as the
//                     built-in language card and never forwarded to a
//                     slot-0 card.)
//   $C(N)XX          256-byte slot ROM (slots 1-7 only — slot 0 has no
//                    slot ROM space; $C000-$C0FF is the I/O page).
//   $C800-$CFFF      2 KB expansion ROM, shared between all slots —
//                    the first claimant normally serves it. SlotBus also
//                    models the measured overlaps (C800Driver).
//
// All callbacks are invoked from the CPU thread under EmulationController's
// stateMutex; cards don't need to lock state for those. Lifecycle hooks
// (onPlug / onUnplug / onReset) are also called under that lock so card
// initialisation can mutate the bus freely.
//
// Default implementations match an empty/inactive socket (device-select and
// slot-ROM reads return the floating bus through openBus(), $FF on a bus with
// no source; the expansion ROM reads $FF; writes silently dropped). Override only the methods your card
// actually implements.

#ifndef POM2_SLOT_PERIPHERAL_H
#define POM2_SLOT_PERIPHERAL_H

#include "CardTraceSink.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string_view>
#include <vector>

namespace pom2 { class Z80; class SmartPortBusUnit; class Block512Backing; class AutosavedMedium;
                 class CentronicsPrinter; }

class SlotBus;

class SlotPeripheral
{
public:
    // Host persistence service; vector indices are media bay numbers.
    virtual std::vector<pom2::Block512Backing*> blockBackings() { return {}; }
    // The same service for whole-image media — floppies, 5.25" and 3.5"
    // (MediaAutosave.h). Indices are drives / bays; entries may be null.
    virtual std::vector<pom2::AutosavedMedium*> autosavedMedia() { return {}; }
    /// What the last save could not put in a file goes to a rescue copy
    /// (MediaRescue.h); nothing owed, nothing done, and a disk once rescued is
    /// not rescued again. Each card that owns media calls its own from its
    /// destructor; the end of a Windows session, which destroys nothing, asks
    /// every card (EmulationController::rescueUnsavedMedia). File I/O: the CPU
    /// worker is stopped.
    virtual void rescueUnsavedMedia() {}
    // The printer on a parallel card's cable (CentronicsPrinter.h): its
    // lines for PrinterPortControl, its paper for the host ImageWriter.
    virtual pom2::CentronicsPrinter* centronicsPrinter() { return nullptr; }
    /// A printer spool reached without a cast (the AI server's /printer/spool
    /// must not link-depend on every card): true when this card has one, with
    /// `next` set as by PrinterCard::drainSpoolFrom. The FujiNet printer unit
    /// and the CCS 7710; `printerSpoolCard` is the name /printer/spool gives.
    virtual bool drainPrinterSpool(std::size_t /*from*/, std::vector<uint8_t>& /*out*/,
                                   std::size_t& /*next*/) const { return false; }
    virtual const char* printerSpoolCard() const { return ""; }
    virtual ~SlotPeripheral() = default;

    /// Short human-readable name (e.g. "Disk II", "Language Card", "80col").
    /// Surfaced in the Hardware menu / status bar.
    virtual std::string_view name() const = 0;
    // A reconstruction must never join a host worker under the state lock.
    virtual bool sessionReplacementReady() const { return true; }
    /// The firmware this card was built with was chosen by the CPU it was
    /// told about (the CFFA's 6502 or 65C02 build, SlotCardFactory). A live
    /// change of CPU kind rebuilds the slots when such a card is plugged
    /// (pom2::applyCpuModeSetting).
    virtual bool firmwareDependsOnCpu() const { return false; }

    /// $C0(8+N)X — 16-byte device-select range. `low4` is the low nibble
    /// of the address (0..15). Reads and writes are dispatched separately
    /// so a card can implement asymmetric semantics (e.g. a 6551's data register: a read takes the
    /// received byte, a write sends one).
    /// A card that decodes no read here drives nothing: the floating bus,
    /// as [D] MAME's base `read_c0nx` (`a2bus.cpp:370` @ a2b6ba2d, `return get_open_bus();`)
    /// and an empty slot. It used to be a hard $FF (bug hunt 2026-11-01);
    /// a bus with no floating-bus source still answers $FF.
    virtual uint8_t deviceSelectRead (uint8_t /*low4*/)              { return openBus(); }
    virtual void    deviceSelectWrite(uint8_t /*low4*/, uint8_t /*v*/) {}

    /// $C(N)XX — 256-byte slot ROM. `low8` is the low byte of the address
    /// (0..255). On real hardware most cards leave this read-only, but a
    /// handful (notably the Sweet Microsystems Mockingboard, which decodes
    /// its 6522 VIAs at $Cn00 / $Cn80 instead of in the 16-byte device-
    /// select range) treat $CnXX as memory-mapped I/O. The SlotBus
    /// forwards both reads and writes; cards that don't override
    /// `slotRomWrite` get the default no-op (matching ROM behaviour).
    /// A card with no slot ROM drives nothing there: the floating bus
    /// (AppleWin's empty-page read; the SoftCard II's CP/M loader counts on
    /// it — sbabcoc's SoftCard2 HARDWARE-REFERENCE.md). It used to be $FF.
    virtual uint8_t slotRomRead (uint8_t /*low8*/)              { return openBus(); }
    virtual void    slotRomWrite(uint8_t /*low8*/, uint8_t /*v*/) {}

    /// $C800-$CFFF — 2 KB expansion ROM. `offset` is the byte offset into
    /// the 2 KB window (0..0x7FF). 0x7FF is also the "$CFFF disable" switch:
    /// SlotBus hands that access to the card that OWNED the window first and
    /// only then releases it (MAME `c800_r` / `c800_w` — the owner's
    /// read_c800(0x7ff) is the byte read, its write_c800 sees the store), so
    /// a card does receive offset 0x7FF; an unowned window reads the
    /// floating bus. Expansion ROM is conventionally read-only, but we
    /// forward writes anyway so cards that hide soft switches in this
    /// window (rare) keep working.
    virtual uint8_t expansionRomRead (uint16_t /*offset*/) { return 0xFF; }
    virtual void    expansionRomWrite(uint16_t /*offset*/, uint8_t /*v*/) {}

    /// Side-effect-free twins of `slotRomRead` / `expansionRomRead`, for the
    /// debugger and memory viewer (`Memory::peekCpuView`): the byte the CPU
    /// would read, with nothing latched, acknowledged or clocked. False =
    /// this card cannot answer without an action (the CFFA's task file) —
    /// the viewer then shows its flat mirror. Since 2026-12-16 a card whose
    /// page is a chip's REGISTERS answers too (the Mockingboard's, the
    /// Phasor's and the Echo+'s 6522s, `Via6522::peek`), and says so with
    /// `slotPageIsRegisters`.
    virtual bool peekSlotRom(uint8_t /*low8*/, uint8_t& /*out*/) const { return false; }
    virtual bool peekExpansionRom(uint16_t /*offset*/, uint8_t& /*out*/) const { return false; }
    /// The $Cn00 page `peekSlotRom` answers is I/O, not firmware: the
    /// debugger shows it but never patches it as ROM
    /// (`Memory::patchDebugRom`). A patch there would replace the CPU's own
    /// register read whenever the register held its patched-over value.
    virtual bool slotPageIsRegisters() const { return false; }
    /// If this card temporarily replaced motherboard ROM in Memory's flat
    /// mirror, return the displaced byte without changing the mapping.
    /// Used only for durable snapshot identity, never on the CPU bus path.
    virtual bool peekDisplacedRom(uint16_t /*addr*/, uint8_t& /*out*/) const { return false; }

    /// Does this card drive the shared $C800-$CFFF (/IOSTB) window at all?
    /// [D] MAME `a2bus.h:136` @ mame0289: `virtual bool take_c800() const { return false; }`
    /// — "override and return true if your card can take over the /IOSTB
    /// space". `apple2e.cpp` read_slot_rom / write_slot_rom claim the window
    /// only when the touched slot's device says yes, so a card with no
    /// expansion ROM (Disk II, Mockingboard, mouse, 4play, Le Chat Mauve…)
    /// must NOT steal it from the card that has one. Cards that override
    /// `expansionRomRead` override this too.
    virtual bool takesC800() const { return false; }

    /// How strongly the card drives $C800 against another that is selected too.
    /// [A] (by report) @retro-mike's II+ matrix, MAME #15619, INTC8ROM_2p: ten
    /// pairs of these five, each the same in either order (SlotBus.h). A pair
    /// with any other card keeps the single-owner fallback.
    enum class C800Driver { Other, Videoterm, Grappler, GrapplerPlus, SuperSerial, Liron };
    virtual C800Driver c800Driver() const { return C800Driver::Other; }

    /// Does an access at `offset` (0-$7FF, from $C800) clear THIS card's
    /// $C800 enable latch? The Apple II convention is one address, $CFFF,
    /// and that is the default.
    ///
    /// [B] Apple II Reference Manual (1979) pp. 84-85: every card "should
    ///     recognize" $CFFF "as a signal to turn their flip-flops off", and
    ///     Fig. 9 "$CFXX Decoding" allows a card to save circuitry "by not
    ///     fully decoding the special location address" — at the price of
    ///     the ROM bytes it then cannot use. So the WIDTH of the decode is a
    ///     per-card fact, read off each card's schematic:
    ///         Super Serial Card            all of $CFxx   (its manual, p. 46)
    ///         ThunderClock Plus            $CC00-$CFFF    (A10, traced board)
    ///         Grappler, Grappler+          $CFF0-$CFFF    (A4-A10)
    ///         Liron                        $CFFE-$CFFF    (A1-A10)
    ///         CFFA 2.0                     $CFEF, $CFFF   (A4 not wired)
    ///         Videoterm                    $CE00-$CFFF    (A9-A10, schematic V8010)
    ///         UltraTerm                    $CFE0-$CFFF    (A5-A10, its manual, App. S)
    ///     [A by report] The SSC, Grappler, Grappler+, Liron and Videoterm
    ///     rows were run on a ][+ (@retro-mike, MAME PR #15619, 2026-06-30,
    ///     screen photo). Each override cites its own source. A card not listed keeps the
    ///     default, which for it is [F]: nobody read its schematic.
    virtual bool releasesC800At(uint16_t offset) const { return offset == 0x7FF; }

    /// The byte read BY the access that releases the window. Default: the
    /// card's own ([D] MAME `c800_r` @ mame0289). Overridden only where it is
    /// known: [A by report] one ][+ (@retro-mike, same photo), SSC and
    /// Grappler+ $FF, Grappler and Liron floating bus; [B] CFFA 2.0, floating
    /// (its CPLD source). A Buffered Grappler+ in a //e gave its ROM bytes
    /// ([A by report] MAME PR #16814, CLRROM_ee_hw photo): not modelled.
    virtual uint8_t releasingRead(uint16_t offset) { return expansionRomRead(offset); }

    /// Does RESET clear this card's $C800 enable latch? By default, no.
    ///
    /// [B] Apple II Reference Manual (1979) p. 85, Fig. 8 "Expansion ROM
    ///     Enable Circuit" (page image): the latch Apple recommends has two
    ///     inputs — S = I/O SELECT, R = $CFFF — and no RESET. The text on
    ///     p. 84 says the flip-flop is set by "the DEVICE SELECT signal (the
    ///     one which enables the 256-byte PROM)": the parenthesis and Fig. 8
    ///     mean I/O SELECT (pin 1), so the text misnames the signal. The //e
    ///     manuals repeat the figure (Fig. 6-1). A card built to it keeps its
    ///     enable across a RESET, and so do [D] MAME (`reset_w` leaves `m_cnxx_slot`,
    ///     mame0289) and AppleWin (4a43bcdb).
    /// There is no general rule beyond that — a card may add the input, and
    /// some did, so this too is read off each schematic:
    ///         clears on RESET:  Super Serial Card, Liron, ThunderClock Plus
    ///         does not:         Grappler, Grappler+, CFFA 2.0, Videoterm
    /// [F] Not read: Memory Expansion (Slinky), Workstation Card,
    ///     UltraTerm, Apple II SCSI Card, ProFile, the 3.5
    ///     Disk Controller (SuperDriveGcrCard), and the HLE SmartPortCard (no
    ///     schematic) — they keep the default.
    virtual bool releasesC800OnReset() const { return false; }

    /// Lifecycle. `onPlug` / `onUnplug` flank a card insertion; `onReset`
    /// fires on Apple II hardware reset (Ctrl-Reset).
    virtual void onPlug()   {}
    virtual void onUnplug() {}
    virtual void onReset()  {}
    /// Loss and restoration of slot power. Most cards share their reset
    /// path; cards with chips disconnected from RESET distinguish it.
    virtual void onPowerCycle() { onReset(); }
    /// POM2's F12, after onReset: a key no Apple II has, for a machine ready to
    /// boot something else. For a card RESET does not reach.
    virtual void onHardReset() {}
    /// Clear a copy of the IWM mode register. The //c keyboard reset
    /// reaches the IWM directly. On the //c+ the MIG controls IWMRES*
    /// separately from slot reset.
    virtual void onIwmReset() {}
    /// The CPU/RAM just jumped in time (rewind, snapshot load). A card that
    /// queues cycle-stamped output and has no snapshot state drops it here.
    virtual void onTimeJump() {}
    /// A Step Back / Run Back just ended, landed or abandoned, with no
    /// HostReplayMute left (EmulationController_TimeTravel.cpp). A card that
    /// kept host-side output out of the replay takes the machine as it is.
    virtual void onReplayEnded() {}

    /// The motherboard ROM is about to be rewritten (`Memory::loadAppleIIRom`,
    /// e.g. Reload ROM) and has just been. A card that maps something OVER
    /// that ROM — the TransWarp's $F000 shadow — lets go before and takes hold
    /// again after, so what it keeps as "the Apple's own bytes" is the NEW
    /// ROM, not the one that was replaced. Without it the reload landed
    /// underneath the shadow, the card went on believing it was mapped, and a
    /// later $C072 put the OLD $F000 page back over the new firmware
    /// (bug hunt 2026-09-16).
    virtual void beforeMainRomReload() {}
    virtual void afterMainRomReload()  {}

    /// Motherboard //c IOU mouse decode. A lifecycle owner in slot 4 may
    /// implement it without supplying any slot firmware or PIA registers.
    virtual bool iicMouseAccess(uint8_t, bool, bool, uint8_t, uint8_t&) { return false; }
    // On-board IOU state belongs in Memory's file snapshots as well as
    // rewind. Ordinary expansion cards leave these hooks empty.
    virtual void saveIicMouseState(std::vector<uint8_t>&) const {}
    virtual bool validateIicMouseState(const uint8_t*, size_t) const { return true; }
    virtual bool loadIicMouseState(const uint8_t*, size_t) { return true; }

    /// Rewind / snapshot hooks. `appendSnapshotState` serializes the card's
    /// volatile runtime state — NOT its ROMs or mounted media — by appending
    /// to `out`; `loadSnapshotState` restores from a blob a previous
    /// `appendSnapshotState` produced. Cards with no rewindable state keep
    /// the default no-ops (and write no per-slot section). A card MUST tag
    /// its blob with its own magic/version and ignore foreign/old data on
    /// load, because the slot it lands in might hold a different card than
    /// when the snapshot was taken. The rewind ring buffer and the
    /// AI-control /snapshot API drive these via per-slot "SLOTn" sections
    /// (see MachineSnapshot). Restoring drive position keeps an in-progress
    /// disk read from corrupting after a rewind.
    /// The PACED CPU clock changed: the standard's crystal x the speed menu's
    /// pacing x any accelerator (EmulationController::applyClockLocked — a
    /// profile switch, a speed-menu change, an accelerator's change of speed).
    /// Only what converts emulated time to HOST time takes it (audio replay
    /// cursors, HostPacing.h); a real-time reference the guest can observe
    /// re-derives on setMachineCpuClock below, or the speed menu reaches it.
    /// Default: no-op (most cards count guest cycles, which is already
    /// standard-correct). Implemented by every card with a cycle-to-time
    /// conversion of its own (23 today: the sound, speech, clock, mouse,
    /// serial, MIDI and Z80 cards, the Disk II, the Liron, the Workstation
    /// Card; grep `setCpuClock(double` for the list). Since 2026-09-07 `setVideoStandard` fans this out to
    /// EVERY plugged card plus the speaker and the cassette, not only the
    /// Mockingboard: a card plugged later via Slot Config used to keep the
    /// NTSC constant under PAL.
    virtual void setCpuClock(double /*hz*/) {}
    /// The MACHINE's own CPU clock: the standard's crystal times any
    /// accelerator, never the speed menu's pacing. The menu's x2 / x4 / MAX
    /// fast-forward the whole machine, so nothing that keeps the machine's
    /// own time may see them (STORAGE-015, 2026-11-08: the Disk II took the
    /// paced setCpuClock value as a 4 MHz CPU against its 1 MHz bus, turned
    /// at a quarter of the program's pace under x4, and DOS 3.3 read
    /// nothing). setCpuClock keeps the paced value for what maps cycles to
    /// host time (audio replay cursors). EmulationController calls this
    /// right AFTER setCpuClock; a host that never does keeps setCpuClock's
    /// behaviour. Default: no-op; phase-0 devices override this separately from
    /// the paced audio replay clock.
    virtual void setMachineCpuClock(double /*hz*/) {}
    /// The video STANDARD's nominal clock (1 022 727 NTSC / 1 015 625 PAL),
    /// never scaled by an accelerator. For a timebase that is MECHANICAL —
    /// a platter's RPM is real time, but the IWM that reads it counts ticks
    /// of the machine's crystal, which an accelerator does not speed up.
    /// Handing such a device the accelerated `setCpuClock` value would make
    /// a //c+-at-4× revolution four times too long. The slot bus's phase 0
    /// is the same kind of clock: MockingboardCard and PhasorCard take it
    /// for their AYs' pin-20 CLOCK and their 6522 timers ([D] MAME
    /// a2mockingboard.cpp:153-206 @ mame0289 clocks the 6522s and AYs at a
    /// fixed 1 022 727 Hz literal, NTSC phase 0 even on its PAL machines,
    /// whatever the CPU does), so a TransWarp no longer raises the pitch or the
    /// tempo. Default: no-op; implemented by every card whose chip runs on
    /// the bus clock or a mechanical timebase (the Liron's Sony mechanisms,
    /// the Mockingboard and Phasor, the Disk II motor, the mice, the clock,
    /// MIDI, S.A.M., A.L.F., Echo and Z80 cards, the TransWarp…).
    virtual void setStandardClock(double /*hz*/) {}
    /// The fractional bus tick a card's SlotBusClock carries under an
    /// accelerator: saved beside the card's state by the SDK (a restore must
    /// put it back, or the timeline it replays drifts by a tick). Default:
    /// a card with no bus clock carries none.
    virtual double busClockFraction() const { return 0.0; }
    virtual void setBusClockFraction(double /*fraction*/) {}

    virtual void appendSnapshotState(std::vector<uint8_t>& /*out*/) const {}
    virtual void loadSnapshotState(const uint8_t* /*data*/, std::size_t /*len*/) {}

    /// The pacing a card with its own processor carries from one slice of
    /// the 6502's time to the next: a Z80's T-states owed or run ahead, a
    /// DMA master's place in the bus cycle, a coprocessor's debt. The
    /// snapshot blob leaves it out, and `loadSnapshotState` starts it again
    /// at zero, which is right for a file or a session (the session record
    /// carries the value in its own field, SessionCardsCpu.cpp). A rewind
    /// frame is the same run, so it records the value BESIDE the blob
    /// (MachineSnapshot's PACEn section, never written to a file) and puts
    /// it back after the blob: without it every replay of the frame ran the
    /// card's processor up to an instruction ahead of the run it repeats.
    /// The blob is the card's own (its tag, then 8-byte words:
    /// `pom2::putReplayPacing`); a load that does not recognise it changes
    /// nothing. Machine-time quantities, so host pacing never reaches them.
    /// A card without a processor may carry machine-time state here too,
    /// when its blob leaves it out and a session format must not change:
    /// an SSI263's rate anchors (MockingboardCard, PhasorCard, EchoPlusCard),
    /// a mouse card's next interrupt edge (MouseCardAppleWin), a head step
    /// still cancellable and the copy of a sector being written (DiskIICard).
    /// Such a card also gives appendReplayWitness, and is then witnessed by
    /// its pacing and that witness, not its whole blob (witnessProcessors).
    /// Default: no processor, nothing carried.
    virtual void appendReplayPacing(std::vector<uint8_t>& /*out*/) const {}
    virtual void loadReplayPacing(const uint8_t* /*data*/, std::size_t /*len*/) {}

    /// What a replay of a rewind frame must arrive on, for a card holding
    /// state out of the 6502's view at the moment that a program reads back
    /// later — RAM it can store into (a RAM card's banks, a RAM disk, a
    /// video card's own VRAM), registers (a 6522's timers, an AY's, a NIC's,
    /// a mouse MCU's RAM) — or that chooses what the machine shows or plays
    /// (the VidHD's latches, the Chat Mauve's colour registers): a replay
    /// that left other values there took another path, and the next reads
    /// or the screen would show it. ONLY what the snapshot blob restores
    /// exactly AND only machine time and the guest's accesses move, so a
    /// faithful replay matches: never what the host feeds (a host socket's
    /// bytes, the pointer, the wall clock, audio-thread synthesis, render
    /// cursors) and never what a restore leaves live. A false refusal of an
    /// exact replay is worse than a missed difference; each card's
    /// override says what it leaves out and why. Compact, because Step
    /// Back and Run Back take it twice per frame under the state lock: RAM
    /// goes in as pom2::replayWitnessHash. A card with a replay pacing
    /// and no witness is compared by its whole blob (EmulationController::
    /// witnessProcessors). Default: nothing.
    virtual void appendReplayWitness(std::vector<uint8_t>& /*out*/) const {}

    /// Cycle pacing — for cycle-driven peripherals (Disk II's stepper, a
    /// future serial card's UART, …). Forwarded by SlotBus from
    /// Memory::advanceCycles().
    virtual void advanceCycles(int /*cycles*/) {}

    /// System soft-switch broadcast — fires for switches outside the
    /// per-slot device-select range that some cards still need to observe
    /// (Le Chat Mauve / Video-7 sniff $C00C/$C00D 80COL and $C05E/$C05F
    /// AN3 to clock their 2-bit FIFO mode register). Forwarded by
    /// Memory::softSwitchAccess() via SlotBus::broadcastVideoSwitch().
    virtual void onVideoSoftSwitch(uint16_t /*addr*/) {}
    /// The WRITE side of the same broadcast, with the data byte — for a card
    /// that latches data off a shared window (the Chat Mauve Eve loads its
    /// CPREG from every write to $C0B0-$C0BF). Defaults to the address-only
    /// hook so cards that only decode addresses see both R and W as before.
    virtual void onVideoSoftSwitchWrite(uint16_t addr, uint8_t /*value*/) { onVideoSoftSwitch(addr); }

    /// CPU clock multiplier this card imposes on the host 6502 — for
    /// ACCELERATORS (Applied Engineering TransWarp, Zip Chip, …), which
    /// speed up the machine's own processor rather than adding one of
    /// their own. EmulationController reads it under the state lock at the
    /// start of every CPU slice (chunkMultiplierLocked) and scales the rest
    /// of the tick's budget by it; a card that changes its speed ends the
    /// slice where it does so (Memory::requestSliceEnd), so the new speed
    /// takes effect at that instruction. 1.0 = stock speed, and any value
    /// <= 0 is ignored. SlotBus takes the lowest slot that is not 1.0.
    virtual double cpuSpeedMultiplier() const { return 1.0; }

    /// True while the card holds a connection on the HOST that restoring a
    /// machine snapshot would drop (the Uthernet II's W5100 closes its
    /// sockets when its state is reloaded). The debugger's Step Back and
    /// Run Back restore rewind frames freely — unlike a scrub, which the
    /// user asks for knowingly — so they are refused while this is true.
    virtual bool holdsHostConnection() const { return false; }

    /// A mouse the host pointer is routed to (EmulationController::
    /// routeHostMouseLocked — the GUI, the AI server, a recording of host
    /// input): the three mouse devices override both.
    virtual bool takesHostMouse() const { return false; }
    virtual void routeHostMouse(uint8_t x, uint8_t y, bool button) { (void)x; (void)y; (void)button; }
    /// After a session load: take `x`/`y` as the host's running counters
    /// WITHOUT turning the difference into motion, and `button` as the host
    /// button. The counters are host state, never in a session; a card the
    /// load built new starts them at 0, so the next routeHostMouse banked the
    /// whole counter as one cursor jump (reconstructSession calls this).
    virtual void seedHostMouse(uint8_t x, uint8_t y, bool button) { (void)x; (void)y; (void)button; }
    /// The host input a mouse holds OUTSIDE its snapshot — where the host
    /// pointer and button stand, motion banked and not yet polled — as one
    /// rewind frame found it. EmulationController records it beside each
    /// frame (keyboardAtFrame_, with the keyboard and the game port) and
    /// puts it back when Step Back / Run Back restore that frame, so a
    /// replay polls the input the original run polled: not the pointer as
    /// it stands now, moved over the screen since the machine stopped, and
    /// not without the motion banked at the frame. In memory only, never in
    /// a file; a load counts as no host input (no noteHostIo). Default:
    /// nothing to record.
    virtual void appendReplayInput(std::vector<uint8_t>& /*out*/) const {}
    virtual void loadReplayInput(const uint8_t* /*data*/, std::size_t /*len*/) {}
    /// True when the mouse's host side already stands at `x`/`y` (the host's
    /// running counters) and `button`, with no motion banked: what a Step
    /// Back that landed (or was given up) asks before it hands the mice the
    /// LIVE host pointer again through seedHostMouse — the frame's pointer
    /// it restored for the replay is not where the host is now, and the GUI
    /// sends nothing until the pointer moves or clicks again (a release made
    /// while stopped was undone, and a drag went on). Default: nothing to
    /// re-seat.
    virtual bool hostMouseStandsAt(uint8_t /*x*/, uint8_t /*y*/, bool /*button*/) const { return true; }

    /// Reads the host's game pads itself, outside Memory's input path (the
    /// 4play, the SNES MAX): a recording of host input cannot keep what it
    /// reads, so one is refused while such a card is plugged.
    virtual bool readsHostPadsItself() const { return false; }

    /// True while this card's own processor runs the machine IN PLACE of
    /// the one in the 6502 socket — an accelerator card holding DMA, not a
    /// coprocessor doing separate work (that is `dmaActive()`).
    /// [D] MAME transwarp.cpp @ mame0289 — the card raises slot DMA at reset
    /// and lowers it only on $C074 = 3 (`lower_slot_dma()`), so between the
    /// two the socket CPU does not execute, whatever speed the card runs at.
    /// [B] AE TransWarp manual v1.1 "Software Control" (OCR) agrees: only
    /// $C074 = 3 passes "processing control to the Apple's processor".
    /// Memory reads it to make a SOCKET accelerator (Zip Chip, FASTChip)
    /// stand down: a halted chip accelerates nothing, and its slow-down
    /// windows time nothing. A card that returns true here must also return
    /// true from `snoopsBus()` — SlotBus asks its cached snooper, not all
    /// eight slots, because the stock-time mapping is asked per IWM access.
    virtual bool holdsHostCpu() const { return false; }

    /// Bus snooping — for cards that watch addresses OUTSIDE their own slot
    /// windows. On real hardware every card sees every cycle; POM2 only
    /// forwards to cards that ask, because the snoop sites sit on the path
    /// of every $C0xx and slot-ROM access. `snoopsBus()` is read at plug
    /// time and cached by SlotBus, so it must not change over a card's life.
    ///
    /// Return true from `busSnoop` to CONSUME the access — the machine then
    /// skips its own handling of it. Only a card that genuinely takes the
    /// address off the bus should do that (the TransWarp does, for its
    /// $C074 speed register, which never reaches the Apple).
    /// True while this card waits for HOST work whose answer the guest is
    /// timing (a served file being read): the CPU worker parks the machine
    /// for the tick, a bounded number of times (EmulationController::
    /// alignedTickBudget). Read under stateMutex, once a tick.
    virtual bool awaitsHostWork() const { return false; }
    virtual bool snoopsBus() const { return false; }
    /// The snooping accelerator's 6502 makes one bus cycle at the Apple's
    /// 1 MHz, starting at 6502 cycle `at`: how many of its own cycles that
    /// costs beyond the one counted, the wait for it included. Memory lengthens the instruction by as much (noteSlowBusCycle).
    virtual int slowBusCycle(uint64_t at) { (void)at; return 0; }
    virtual bool busSnoop(uint16_t /*addr*/, bool /*isWrite*/, uint8_t /*value*/)
    {
        return false;
    }

    /// DMA bus mastery — for cards that halt the 6502 and drive the bus
    /// with their own processor (Microsoft SoftCard's Z80). The slot DMA
    /// priority chain is wired on the board ([B] Sather, *Understanding
    /// the Apple II* p. 4-14, see SlotBus::dmaClaimant); [D] MAME
    /// a2bus.cpp:265-268 @ mame0289 forwards the line with no arbitration.
    /// While `dmaActive()` returns
    /// true, EmulationController's frame loop hands each CPU budget
    /// slice to `dmaRun(cycles)` instead of `M6502::run` — `cycles` is
    /// in **6502 cycles** and the card must keep `Memory::advanceCycles`
    /// fed in that same domain (emuCycles never leaves the 6502 clock).
    /// Return the cycles actually consumed (overshoot allowed, same
    /// contract as M6502::run). At most one card should claim DMA;
    /// SlotBus::dmaClaimant() picks the lowest slot if several do.
    ///
    /// Hand-over latency contract: the claimant scan happens once per
    /// ~4096-cycle chunk. For an instruction-precise grant a claiming
    /// card must ALSO end the 6502's in-flight run() chunk by calling
    /// M6502::stop() from the access that claims the bus (SoftCardZ80
    /// does; see its slotRomWrite) — a card that only flips dmaActive()
    /// gets chunk-granular arbitration, up to 4096 cycles late.
    virtual bool dmaActive() const { return false; }
    virtual int  dmaRun(int /*cycles6502*/) { return 0; }
    /// One debugger Step of the bus master's processor (Step, and the unit
    /// Step Back and Run Back replay in): exactly ONE instruction — a Z80
    /// DD/FD prefix with its opcode. Returns the CPU cycles it advanced,
    /// which may be 0: a 6 MHz Z80 on its own RAM (the ALS card) retires an
    /// instruction inside one bus cycle, and a bus-clocked one under a
    /// FASTChip slower than the Apple does too. The fraction is carried, so
    /// N Steps advance the bus exactly as one run of the same N instructions.
    /// The default, dmaRun(1), is at least one instruction.
    virtual int  dmaStepOne() { return dmaRun(1); }
    /// Where the card's processor stands inside the current CPU cycle. With
    /// the cycle counter it makes a position that grows with every
    /// instruction (the cycle first, then this), so a replay stops on the
    /// instruction a Step stopped on when several share one cycle
    /// (EmulationController::dmaPhaseNow). 0 for a card whose every
    /// instruction moves the counter.
    virtual double dmaPhase() const { return 0.0; }

    /// On //c-class machines the forced INTCXROM masks ALL slot ROM
    /// ($C100-$CFFF). POM2 punches a single hole for a built-in SmartPort
    /// whose $Cn00 firmware substitutes for the machine's own — on the 16 KB
    /// //c, which has no 3.5" firmware, and for the //c+'s host-served HDV.
    /// Only while the card actually holds bootable media, so an empty
    /// SmartPort never presents a half-working bootable signature to the
    /// //c autostart (which would JMP $0801 into garbage). The 32 KB //c
    /// does not use this at all: its real firmware serves the port through
    /// `smartPortBusUnit()` below. Default: ROM stays masked. See
    /// Memory::memRead + SmartPortCard.
    virtual bool exposesIicOnboardRom() const { return false; }

    /// A //c-class machine has no slots, but it does have an internal
    /// expansion connector, and a card on it answers at a FIXED page of the
    /// $Cn00 window — not at "its slot", which on a //c is a POM2 fiction.
    /// Return that page (1-7) to be routed there through the forced
    /// INTCXROM mask, reads and writes alike; -1 (the default) means the
    /// card has no such window.
    ///
    /// The Mockingboard 4c is the case this exists for: it plugs into the
    /// //c's internal connector and answers at $C400-$C4FF like a slot-4
    /// Mockingboard, while POM2's slot 4 on that profile is held by the
    /// native IOU mouse — which is not a card at all on real hardware.
    virtual int iicRomWindowPage() const { return -1; }

    /// This card's audio output, or null if it makes no sound. On the base
    /// since 2026-09-12 so a mixer can WALK the bus instead of knowing three
    /// card names: `Pom2Core::pullAudio` knew about one Mockingboard and
    /// nothing else, so an embedder heard silence from a Phasor, an Echo+ or
    /// a second Mockingboard that the GUI played fine. The sound cards
    /// already declare exactly this signature.
    virtual class AudioSource* audioSource() { return nullptr; }

    /// The card's Z80, for a card that carries one (SoftCard, SoftCard II,
    /// Applicard, Premium SoftCard, ALS). `SlotBus::setZ80Observer` hangs
    /// the OS-call trace on it, at plug time too.
    virtual pom2::Z80* z80Core() { return nullptr; }

    /// The OS-call trace's line sink, hung by `SlotBus::setCardTrace` (at
    /// plug time too) while a card trace is on; null otherwise. A card that
    /// has something to say tests it and calls `onCardLine`.
    void setCardTrace(pom2::CardTraceSink* sink) { cardTrace_ = sink; }
    pom2::CardTraceSink* cardTrace() const { return cardTrace_; }

    /// SmartPort **bus** units this card can put on a //c's external disk
    /// port. The 32 KB //c's own firmware talks to its 3.5" drive as an
    /// intelligent device over the IWM (`SmartPortBusDevice`); a card that
    /// answers here is what that firmware finds, enumerates and boots from,
    /// with no ROM substitution at all. Default: nothing on the port.
    virtual int smartPortBusUnitCount() const { return 0; }
    virtual pom2::SmartPortBusUnit* smartPortBusUnit(int /*index*/) { return nullptr; }
    /// Side-effect-free twins of the two above, for a host observer (the
    /// debugger's peek through IIcExternalSmartPort::peekLive): the unit
    /// count, and whether the unit at `index` holds media, as the chain
    /// names them — or would at its next numbering — WITHOUT numbering it
    /// (the numbering is the guest's: SmartPortCard::chainLength).
    virtual int  smartPortBusUnitCountPeek() const { return smartPortBusUnitCount(); }
    virtual bool smartPortBusUnitHasMediaPeek(int /*index*/) const { return false; }

    /// Slot number assigned by the bus at plug-time (1..7), or -1 before
    /// `SlotBus::plug()` adopts the card. Concrete cards may still carry
    /// their own constructor-time slot field for ROM addressing reasons
    /// (the SSC bakes slot into its PR# trampolines), but `busSlot()` is
    /// the authoritative source once attached.
    int busSlot() const { return busSlot_; }

    /// Whether this slot's contribution to the wire-OR'd CPU IRQ line is
    /// currently asserted. Mirrors what `assertIrq()` last published to
    /// the bus — useful for debug panels and tests.
    bool slotIrqAsserted() const { return irqAsserted_; }

    /// Whether this slot is pulling the bus /NMI line (pin 29) low. Mirrors
    /// what `assertNmi()` last published.
    bool slotNmiAsserted() const { return nmiAsserted_; }

protected:
    /// Assert (true) or release (false) this slot's contribution to the
    /// CPU's wire-OR'd IRQ line. Idempotent — repeated true→true or
    /// false→false calls are no-ops, so cards don't need their own edge
    /// tracking. Safe to call before plug (becomes a no-op until SlotBus
    /// attaches the card). `SlotBus::plug()` and `SlotBus::unplug()`
    /// auto-release any still-asserted bit before letting the card go,
    /// so cards rarely need to clear in `onUnplug()` themselves.
    void assertIrq(bool asserted);

    /// Pull (true) or release (false) the bus /NMI line, pin 29. Every slot
    /// shares it, wire-OR'd like /IRQ, but the 6502 takes an NMI on the
    /// FALLING EDGE of the line, not on its level: SlotBus raises one NMI when
    /// the first card pulls it low, none while it stays low (a second card
    /// joining, or this one re-asserting), and another only after every card
    /// has let go. Idempotent; auto-released on unplug, as `assertIrq`.
    /// [B] Apple II Reference Manual (1979), Table 33 — pin 29 /NMI;
    /// [B] MCS6500 hardware manual — NMI is edge-sensitive.
    /// `cyclesAgo`: from advanceCycles, how many CPU cycles before the end of
    /// that span the line fell; 0 for an access, its instruction's last cycle.
    /// The 6502 decides by it which instruction it interrupts (M6502::setNMI).
    void assertNmi(bool asserted, int cyclesAgo = 0);

    /// Set this slot's /NMI contribution from a RESTORED state (a snapshot or
    /// session load) with no edge: the restored machine had already seen
    /// that edge. Releasing through it is the same as `assertNmi(false)`.
    void restoreNmiLevel(bool asserted);

    /// What this card should return from a decoded address it does NOT
    /// drive — [D] MAME's `get_open_bus()` tail (@ a2b6ba2d), which several a2bus cards end
    /// their `read_c0nx` on (`a2cffa.cpp:224`, `a2mockingboard.cpp:48`, …).
    /// `SlotBus::openBus()` forwards to the source `Memory` installed with
    /// `setFloatingBusSource` (hunt #3); a card that is not plugged, or a
    /// bus with no source (several test harnesses), gets $FF — the constant
    /// that was hard-coded everywhere before.
    uint8_t openBus() const;

    /// The machine's CPU cycle counter (`Memory::cycleCounter`), for a card
    /// that must phase an event to the BEAM rather than to its own reset —
    /// the frame is `counter % (lines * 65)`, exactly how Memory places VBL.
    /// nullptr when the card is not plugged, or its bus has no Memory behind
    /// it (standalone test harnesses). Read the pointer once at plug/reset;
    /// dereferencing it per instruction is one load, no call.
    const uint64_t* busCycleCounter() const;
    /// How far into the in-flight instruction the current bus access is
    /// (SlotBus::accessCycle - the machine's counter); 0 when unplugged or
    /// standalone. Add it to a card clock that only advances per instruction.
    uint64_t busAccessOffset() const;
    /// SlotBus::nextVblCpuCycle for this card's bus; 0 when unplugged.
    uint64_t busNextVblCycle(uint64_t cpuNow) const;
    /// SlotBus::videoAccessCycle: the access being made now on the beam's
    /// clock; 0 when unplugged or standalone.
    uint64_t busVideoAccessCycle() const;

    /// The //e's auxiliary 64 KB as the CPU currently sees it — the bank
    /// RAMWRT / 80STORE write, i.e. the selected RamWorks bank
    /// (`Memory::auxData`). For a card that OBSERVES aux RAM the way a
    /// video card watches the bus go by (VidHD's Super Hi-Res, VidHDCard.h).
    /// Read-only; nullptr when the card is not plugged or its bus has no
    /// Memory behind it. Stable for the Memory's lifetime.
    const uint8_t* busAuxRam() const;
    /// The keyboard's count of key strobes (Keyboard::strobeCount), which the
    /// //c wires to its second ACIA. Null when nothing is behind the bus.
    const std::atomic<uint32_t>* busKeyStrobes() const;
    /// A printer interface's access: bring the host printer's mechanism to
    /// this emulated instant (SlotBus::syncPrinter, MachineTimeDevice.h) —
    /// `newBytes` the bytes the access just spooled, -1 for a status read.
    /// No-op unplugged.
    void syncHostPrinter(int newBytes) const;

private:
    friend class SlotBus;
    /// Called by SlotBus::plug() right BEFORE onPlug(), so onPlug already sees busSlot() and can assertIrq(). Wires the card to
    /// its bus + slot number so `assertIrq()` can fan out.
    void attachToBus(SlotBus* bus, int slot);
    /// Called by SlotBus::plug()/unplug()/clear() right AFTER onUnplug(), so onUnplug still runs attached. Drops any pending IRQ contribution and the /NMI pull,
    /// and clears the bus pointer so a
    /// post-unplug stray assertIrq() is a no-op.
    void detachFromBus();

    SlotBus* bus_       = nullptr;
    int      busSlot_   = -1;
    bool     irqAsserted_ = false;
    bool     nmiAsserted_ = false;
    pom2::CardTraceSink* cardTrace_ = nullptr;
};

namespace pom2 {
/// The shape of a replay pacing blob (SlotPeripheral::appendReplayPacing):
/// the card's 4-byte tag, then 8-byte little-endian words. It lives in this
/// process's rewind ring; a speech card's also reaches a file, in a
/// session's SSIPACE section (SessionSnapshot.h), and a Disk II's head step
/// in its D2STEP section.
inline void putReplayPacing(std::vector<uint8_t>& out, const char (&tag)[4],
                            std::initializer_list<uint64_t> words)
{
    out.insert(out.end(), tag, tag + 4);
    for (const uint64_t w : words) {
        for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>(w >> (8 * i)));
    }
}
/// The words back. False, and nothing written, unless `data` is exactly the
/// tag and `count` words: another card's blob, or none.
inline bool getReplayPacing(const uint8_t* data, std::size_t len, const char (&tag)[4],
                            uint64_t* words, std::size_t count)
{
    if (!data || len != 4 + 8 * count || std::memcmp(data, tag, 4) != 0) return false;
    for (std::size_t i = 0; i < count; ++i) {
        words[i] = 0;
        for (int b = 0; b < 8; ++b) words[i] |= uint64_t(data[4 + 8 * i + std::size_t(b)]) << (8 * b);
    }
    return true;
}
inline uint64_t pacingBits(double v) { uint64_t b = 0; std::memcpy(&b, &v, sizeof b); return b; }
inline double pacingValue(uint64_t b) { double v = 0.0; std::memcpy(&v, &b, sizeof v); return v; }

/// A 64-bit digest of `len` bytes for the replay witness: two runs of the
/// same machine compared within this process, never written anywhere (host
/// byte order). Eight independent lanes, so it reads megabytes at about the
/// speed of a memcpy (0.5 ms for the 10.5 MB of an 8 MB RamWorks on an M1).
/// Each step is a bijection of its lane, so one differing 8-byte word always
/// changes the digest; several can only cancel by chance. Chain calls by
/// passing the previous result as `seed`.
inline uint64_t replayWitnessHash(const uint8_t* data, std::size_t len, uint64_t seed = 0)
{
    constexpr uint64_t k = 0x9E3779B97F4A7C15ull;
    uint64_t lane[8];
    for (int j = 0; j < 8; ++j) lane[j] = (seed + uint64_t(j) + 1) * k;
    std::size_t i = 0;
    for (; i + 64 <= len; i += 64)
        for (int j = 0; j < 8; ++j) {
            uint64_t w = 0;
            std::memcpy(&w, data + i + 8 * j, 8);
            const uint64_t l = (lane[j] ^ w) * k;
            lane[j] = l ^ (l >> 31);
        }
    uint64_t h = (seed ^ uint64_t(len)) * k;
    for (; i < len; ++i) h = (h ^ data[i]) * k;
    for (const uint64_t l : lane) { h = (h ^ l) * k; h ^= h >> 29; }
    return h;
}
/// The digest appended as 8 bytes, for appendReplayWitness.
inline void putReplayWitnessHash(std::vector<uint8_t>& out, const uint8_t* data, std::size_t len)
{
    const uint64_t h = replayWitnessHash(data, len);
    uint8_t bytes[8];
    std::memcpy(bytes, &h, sizeof bytes);
    out.insert(out.end(), bytes, bytes + sizeof bytes);
}
}  // namespace pom2

#endif // POM2_SLOT_PERIPHERAL_H

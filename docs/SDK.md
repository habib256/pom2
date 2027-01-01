# POM2 core SDK policy

POM2 exposes one optional C++17 facade: `include/pom2/core.hpp`, implemented by
`src/Pom2Core.cpp` and its siblings `Pom2Core_Machine.cpp`,
`Pom2Core_Snapshot.cpp` and `Pom2Core_Display.cpp` (one `Core::Impl`,
`Pom2CoreImpl.h`). It is a PIMPL wrapper, so a consumer never sees an internal
definition.

| Looking for | Section |
|---|---|
| `run`/`step`, ROM loading, paddles, keyboard, audio, Disk II | [Scheduling, input and frontend boundaries](#scheduling-input-and-frontend-boundaries) |
| `setCpuState`, `setBusWatch`, `readRam`, `keyboardState` | [CPU registers](#cpu-registers), [Observing the bus](#observing-the-bus), [Inspecting RAM and the keyboard](#inspecting-ram-and-the-keyboard) |
| Which machine, what the //c and //c+ build in | [Machines and the //c](#machines-and-the-c) |
| 3.5" disks, hard disks | [3.5" SmartPort](#35-smartport), [Hard disk](#hard-disk) |
| Sound cards, cassette, drive sounds, MIDI | [Mockingboard and cassette](#mockingboard-and-cassette) |
| Display modes, monitors, Le Chat Mauve, TMS9918A | [Rendering](#rendering), [Display state and the RGB card](#display-state-and-the-rgb-card), [E-Z Color](#e-z-color-tms9918a) |
| Mouse, RamWorks, accelerators, clock | [Mouse](#mouse), [RamWorks](#ramworks), [Accelerators and the clock](#accelerators-and-the-clock) |
| Saved states | [In-memory snapshots](#in-memory-snapshots) |
| Capabilities, ROM files per machine, dependencies, packaging | [Delivery](#delivery), [What ships](#what-ships), [Building a consumer](#building-a-consumer) |

Its contract is pinned by the `pom2_core_api` test, which drives the facade
through a boot, a display frame, audio pulls, a disk mount, a slot-5 boot off an
800 KiB image with a write that is flushed and read back from the host file, and
a full cassette record/save/clear cycle, and asserts the header stays
self-contained. The hard disk half has its own test, `pom2_core_hdd`.

## Scheduling, input and frontend boundaries

### Running the machine

`Core` is single-threaded and has no wall-clock pacing or host device loop.
The embedding host schedules `run(minCycles)` or `step()`; `run` returns the
actual executed cycles and may overshoot the requested budget at an instruction
boundary. `CoreConfig` selects CPU silicon, PAL/NTSC timing and IIe memory
at construction, with an initially empty expansion bus — or a named
`Machine` (see [Machines](#machines-and-the-c)).

The default `CoreConfig{}` selects NMOS 6502, NTSC and non-IIe memory. It does
not select the desktop's enhanced PAL //e profile. Instances are movable,
noncopyable and must not be accessed concurrently. `run(0)` or a negative
budget returns zero without executing an instruction.
Returned cycles measure elapsed emulated time, not retired instructions:
a halted CPU still advances device time in two-cycle idle steps. Check
`cpuState().halted` when deciding whether guest execution can make progress;
reset clears that halt state.

Soft reset preserves A/X/Y, but reloads PC from the reset vector, updates P
and decrements SP. Hard reset clears A/X/Y while preserving RAM; cold boot
also resets RAM to POM2's power-on pattern. Reset calls do not reopen media
or reload firmware files.

### ROMs and the bus

`loadRom` and `loadCharacterRom` load the paths supplied by the host; they do
not run the desktop profile-selection workflow or start execution. Choose the
construction settings, load firmware, attach devices and then call `coldBoot`
or a boot method. `read`/`write` perform real emulated bus accesses, including
soft-switch side effects; they are not memory-inspector peeks. Failed
load/attach/save/boot operations report their error through `lastError()`;
queries such as `diskInserted()` can return `false` as an ordinary result.

System ROM loading recognizes 12/16/20/32 KiB layouts: 12 KiB maps at
`$D000`, 16 KiB at `$C000`, and a 20 KiB dump skips its first 4 KiB before
mapping the remaining 16 KiB. For 32 KiB, `lowerBankFor32K=false` selects
the upper firmware half of a combined //e dump; `true` selects //c bank 0
and retains its alternate bank. Other accepted sizes from 2–64 KiB use
best-effort placement at the top of memory; acceptance alone does not make
an arbitrary dump compatible with the chosen machine. Character ROM data
is loaded separately through `loadCharacterRom`.

### Paddles and keyboard

`setPaddle(0..3, value)` and `setPaddleButton(0..2, pressed)` expose the full
game port. $C063 floats high, and pressing button 2 pulls it to 0.
`setJoystickAxes(x, y)` is a convenience for paddles 0/1 only;
deadzone, inversion, right-stick mapping and host gamepad discovery belong
to the embedding frontend. `queueKey`/`pasteText` inject characters, while
`setKeyHeld`/`releaseHeldKeys` supply physical IIe AKD state separately.

`queueKey` models a single hardware latch: without pending paste bytes,
another call replaces an unread character. While paste bytes remain queued,
live keys append after them. Values are masked to 7 bits; II/II+ memory mode
also folds ASCII lowercase to uppercase. Use `pasteText` for a whole string
rather than calling `queueKey` repeatedly before running the guest.

`pasteText` normalizes CR/LF/CRLF to CR, drops controls below `$20` except
CR and tab, and applies the same II/II+ case fold. A well-formed UTF-8 buffer
uses best-effort ASCII transliteration of supported accents/punctuation;
unsupported Unicode characters are omitted. Other buffers use Apple
high-ASCII masking. New paste input is limited by a 4096-character capacity
including pending input and can be truncated. The return value counts
accepted output characters, not consumed input bytes or characters already
read by the guest; it cannot serve as a UTF-8 retry offset. Delivery follows
guest keyboard polling: after clearing the strobe, the next `$C000` read
promotes a queued character. `pasteText` does not run the CPU or wait for
the text to be consumed.

### Frames and audio

`renderFrame()` returns a borrowed CPU-rendered framebuffer without OpenGL;
the next render, move-assignment or destruction invalidates the view. Pixels are
packed as `0xAABBGGRR` in `uint32_t` values; use the returned width and height.
What that picture is, and is not, is [§ Rendering](#rendering).

For audio, configure the sample rate before running cassette code. Pull either
the speaker-only stream or the complete stereo mix for a given span of guest
time, because both consume the same speaker timeline. `pullSpeakerAudio` takes
one float per frame; `pullAudio` takes two interleaved floats per frame, left
then right. Their default rate is 44100 Hz. Allocate the caller-owned buffers
accordingly.

Both audio pulls fill and return the requested frame count, including silent
samples; the return value is not an available-audio count. A null buffer,
zero frame count or zero sample rate returns zero. Pulling audio does not
advance the CPU. The host must coordinate emulation and output scheduling;
the facade exposes no desktop pause/suspend or master-mixer controls.

`pullAudio` uses the application's shared mix law with unity master gain,
unmuted stereo output and a final clamp to `[-1, +1]`. It visits the speaker,
cassette and every attached card audio source. `pullSpeakerAudio` bypasses
that final mixer clamp and returns the filtered speaker signal with its
source gain applied; it does not promise the same amplitude bound. Apply
any host output limit required by the destination format.

### Disk II and slots

Disk II drive indices, SmartPort unit indices and hard disk unit indices are
**0 and 1**, while expansion slot numbers are **1 through 7**. The facade
provides one Disk II controller with its two drives (slot 6 by default), one
optional SmartPort controller (slot 5 by default), one optional hard disk device
(slot 7 by default), and multiple Mockingboards in separate empty slots (slot 4
by default).

`diskReadRecently(maxBusCycles)` reports recent Disk II data reads on the
selected drive in emulated bus cycles. A frontend can use this to speed up
floppy loading while a game that leaves the motor spinning keeps ordinary
playback speed.

`diskBeingWritten(drive)` is true while the program is in the middle of a
sector write to that drive. A frontend that saves disks on a timer can wait
for it to turn false, so a WOZ is never saved with half a sector. A disk
inserted or ejected meanwhile ends that write on the outgoing disk: the
incoming one never takes the rest of the sector.

`attachDiskII(bootRom, sequencerRom, slot)` takes any slot from 1 to 7: the
P5 PROM finds its own slot at run time (`JSR $FF58`), so a controller in
slot 5 boots at `$C500` and hands the boot sector X = `$50`. A second call
replaces the controller after successfully loading the new PROMs, moving it
when the slot differs; it does not retain the mounted disks. A different card
in the requested slot refuses attachment, and a //c, whose disk port is wired
to slot 6, refuses any other. SmartPort can be attached only once, and
SmartPort/Mockingboard attachment requires an empty destination slot.
A 13-sector disk (DOS 3.1/3.2, `.d13` or a WOZ) switches the controller to
its 13-sector boot page while it is in drive 0: POM2's own (`DiskIIBootRom13.h`)
unless `setDiskII13SectorRoms(bootRom13, sequencerRom13)` gave it Apple's
341-0009 (which then always wins) and 341-0010 (kept, not run: the 16-sector
sequencer reads 5-and-3 too). Call it after `attachDiskII`.
`bootDisk()` cold-boots and enters `$Cn00` of the controller's slot; its
success means that the controller/PROM/media preconditions passed, not that
the guest has completed booting. It needs a disk in **drive 0**: the PROM
boots drive 1 and nothing else, so a disk in drive 1 alone is refused rather
than left spinning. As `bootSlot` does, it returns false after the cold boot
when the machine maps its own firmware over that page (slot 3 on a //e).
`bootSlot(n)` on the controller's slot is `bootDisk()`.

Both drives take `insertDisk`, `ejectDisk` and `diskInserted`. `detachDisk(drive)` (and
`detachSmartPortDisk(unit)`) keeps a mounted disk writable by the guest while
nothing reaches its file: for a host that cannot keep a working copy and
must still run as its netplay peers do.
`flushDisk(drive)` writes the guest's writes back to the image file without
ejecting, as `flushSmartPortDisk` does. `setDiskWriteProtected(drive, on)` is
a sticker over the mounted disk's notch: the guest reads the drive's
write-protect line and nothing reaches the image or its file, until the disk
is ejected or replaced. Protecting first writes back what the guest already
wrote. It never touches the file's read-only bit, which stays the
application's notch (`MediaNotch.h`), and lifting it cannot unprotect a
read-only file, a write-protected WOZ/2IMG, or a run under
`POM2_MEDIA_WRITE_DEFAULT=protected`. `diskWriteProtected(drive)` reports the
protection the guest sees, whatever its cause.

### What the facade leaves to the application

The desktop/browser `.pom2session` workflow, automatic machine reconstruction,
bank-aware debugger and source panel are not methods on this public facade.
They belong to the application/controller layer. Linking `POM2::core` does
not expose them through `include/pom2/core.hpp`; see
[sessions](session-format.md) and [debugging](debugger-banks.md) for those
application contracts.

## CPU registers

`setCpuState(state)` overwrites A, X, Y, P, S and PC at the current
instruction boundary; the next `step()`/`run()` executes at the new PC.
`cycles` and `halted` in the struct are ignored, and nothing else moves: the
cycle counter, every soft switch (80STORE, RAMRD/RAMWRT, ALTZP, the language
card, video) and a pending IRQ stay as they were — what a trampoline through
the RESET vector cannot promise, since a //e reset clears them. P's bit 5
reads 1 on every 6502 and is forced. A CPU halted by STP, KIL or WAI is
released. A host calls a guest routine by writing
the return address minus one on page 1, setting S and PC, and stepping until
the PC comes back (pinned by `pom2_core_api`, NMOS and 65C02).

## Observing the bus

`setBusWatch(fn)` receives each **CPU** bus access to a watched address, after
it was performed, with the value read or written and the cycle it lands on —
the instruction's own data cycle, the stamp the video soft-switch log uses,
on the clock `cpuState().cycles` counts. `watchAddresses(first, last, reads,
writes)` arms a range (ranges add up); `clearWatchedAddresses()` disarms
everything and an empty `setBusWatch({})` turns reporting off. Opcode fetches,
interrupt stack pushes and soft-switch reads count. The host's own
`read()`/`write()`, and the facade's peeks (boot signatures, the mouse's
screen holes), do not: reporting is limited to `run()`/`step()`. Write watches
cost nothing on the fast path; a read watch sends every bus read out of line
while one is armed (`Memory.h` § Read watchpoints), so arm only what you
watch. Do not call `run()` or `step()` from the callback.

`speakerToggleCount()` counts speaker toggles — accesses to `$C030-$C03F` —
since the Core was created, a host `read()`/`write()` there included: on the
bus it clicks too.

## Display state and the RGB card

`displayState()` returns the video soft switches as the motherboard holds
them, without side effects: `text`, `mixed`, `page2`, `hiRes`, and on a //e
`eightyColumn`, `doubleHiRes` (the DHIRESON latch, `$C05E`), `altCharSet` and
`eightyStore`; `an3` follows `$C05E`/`$C05F` on every machine. On a ][+ — which
has no `$C01A-$C01F` status reads — the //e fields stay false. The screen
shows double hi-res only when `doubleHiRes`, `eightyColumn` and `hiRes` are
set and `text` is not.

`attachRgbCard(slot, model)` installs a Le Chat Mauve. `LeChatMauveFeline` is
the //e's aux-slot card (slot 7 by convention; it needs //e memory);
`LeChatMauveIIcAdapter` is the "Adaptateur IIc" on the //c's DB-15 and needs
`Machine::AppleIIc` or `Machine::AppleIIcPlus`, where `slot` is ignored and the adapter is kept on slot
7, as in the application. One card per core. Its mode latch is the
patent's two-bit shift register: each `$C05E`→`$C05F` edge pushes the current
80COL level, so `$C00C,$C00D` gives the mixed mode, `$C00C,$C00C` 560 dots
and `$C00D,$C00D` 140 colours (the power-on mode; a reset leaves the latch as it is, and the ROM's reset `$C05F` can clock it once with 80COL off).
`rgbDhgrMode()` reports `Color140`, `Mono560` or `Mixed` — `Color140` with no
card. The card has no slot ROM and no I/O space, so a program cannot detect
it. With the card attached, `setRgbMonitor(true)` selects its RGB picture for
`renderFrame()`. The default and `setRgbMonitor(false)` use composite.

## E-Z Color (TMS9918A)

`attachEzColor(slot, siliconStrict = true)` installs Steve Ciarcia's E-Z
Color Graphics Interface (BYTE, August 1982) in an empty slot of a ][+ or a
//e — a //c refuses, one card per core. It has no ROM and decodes A0 only
(BYTE's Fig. 4): every even `$C0nX` is the VDP's data port, every odd one
its register / status port, so a probe of any other `$C0nX` touches the chip
(find the card by writing a VRAM byte and reading it back). The VDP is
POM1's TMS9918; its `/INT` (R1 bit 5 with the frame flag F, dropped by a
`$C0n1` read) goes where jumper JP2 takes it — `/NMI` by default, as
published — and a bus reset resets it.

- `setEzColorInterrupt(EzColorInterrupt)` moves JP2: `Nmi` (the default,
  bus pin 29, the wiring BYTE published), `Irq` (pin 30, the card rewired,
  as MAME has it) or `Open` (no interrupt). An NMI is taken on the line's
  falling edge: one per frame as long as the handler reads `$C0n1`, none
  while `/INT` stays low, and `SEI` does not mask it — a handler that reads
  the status while the program is between the two bytes of a register write
  tears that pair. `ezColorState().interrupt` reports the position.
- **Nothing is saved on an NMI.** Every Apple II ROM vectors `$FFFA` straight
  to `$03FB`. The IRQ path is not the same: the ][ / ][+ Monitor stores A at
  `$45` before `JMP ($03FE)` (`$FA40`), the enhanced //e pushes A, X, Y and
  the memory state and takes the handler's `RTI` back into the ROM
  (`$C3FA`). A handler shared by both vectors therefore opens `$03FB` with
  `STA $45` and jumps to the common code, which restores A from `$45`
  before its `RTI` (pom2games' note, 2026-11-16).
- `ezColorState()` reads R0-R7, the status (F, 5S, C, fifth-sprite number),
  the VRAM pointer, `/INT`, the mode and the drop counter **without touching
  the chip**: F stays set until the guest reads `$C0n1`.
- `ezColorVram(out, len, from)` copies VRAM (16 KB, wrapping).
- `renderEzColorFrame()` is the card's own monitor, 288 × 216 (the 256 × 192
  picture at x 16, y 12 inside the R7 border), `0xAABBGGRR`, the same lifetime
  as `renderFrame()`. The VDP paints it line by line as its beam passes, so
  below the beam it still shows the previous frame; sample it at a fixed point
  of the frame (after the guest's VBlank wait) for comparable captures.
- **The access window.** With `siliconStrict` (the default, and what the
  application runs) a data access that comes before the chip has served the
  last one takes its place, as on the part, and is counted in `droppedAccesses`;
  `resetEzColorDropCount()` zeroes it. The gap is not one fixed figure: it
  comes from openMSX's TMS9918 access-slot tables, so it depends on the mode
  and on where the beam is. Measured over three frames of data writes
  (`ezcolor_card` pins it): **8 cycles apart is never dropped** in any mode;
  7 drops in Graphics I / II, while Multicolor needs 7 and Text 3; in VBlank
  or with the display off 2 or 3, except on VBlank's last line, which with
  sprites (every mode but Text) has the display's window: end a burst within
  4 360 cycles after F (TI promises 4.3 ms: 4 398 on NTSC, 4 367 on PAL). A program keeping ≥ 18 cycles is well inside. A stream
  that comes too close loses a few bytes and stays in step: the slot takes the
  newer byte, the next address is left unwritten, and the pointer advances for
  both, as measured on real chips (sources at `TMS9918::owedIncrements`); a
  read that overtakes one not yet about to be served puts the stream one late.
  A status read never loses F here, where the chip misses about one frame in 25
  under a 7-cycle poll. Strict mode also
  makes R1 bit 7 select 4 KB / 16 KB addressing, as the silicon does: set it.
- **Time.** The VDP runs on CPU cycles (it advances with each instruction,
  catching its raster up to the beam at every write), on its own frame of
  262 lines of 342 VDP clocks (192 active): 17 030 cycles on an NTSC core, 59.92 Hz
  (about 16 949 cycles) on a PAL one — the card has its own crystal. Same cycles, same VRAM, same picture,
  same drops.

## Mouse

`attachMouse(slot, model, romDirectory)` installs the Apple Mouse Interface
Card in an empty slot (4 by convention), reading `mouse_341-0270-c.bin`
(and, for `MouseModel::AppleMouse`, the MC68705 program ROM
`mouse_341-0269.bin`) from `romDirectory`. `AppleMouse` runs Apple's firmware
on both chips, as MAME does; `AppleMouseAppleWin` runs the slot EPROM
against AppleWin's high-level MCU. Movement, button and VBL interrupts
(at the beam's line 192) reach the 6502 through the slot bus, as in the
application. One mouse per core.

`moveMouse(dx, dy, button)` is relative motion — what the card's hardware
receives — and exact on every model: each step's delta is banked until the mouse
polls it, however many calls fall between two run slices.
`setMouse(x, y, button)` aims at an absolute position in the firmware's clamp
window (the units of the slot's screen holes `$0478+n`/`$04F8+n`). It is a
closed loop, the application's (`MouseSync.h`): each call pushes at most ±127
per axis toward the target, and pushes nothing while the previous correction
has not been consumed and published — the MCU replays a push as quadrature
over several frames, and correcting against a stale position overshoots.
Call it once per frame; it returns true when the card reports the target.
Pinned through Apple's own firmware (INITMOUSE, SETMOUSE, READMOUSE, and
about one VBL interrupt per frame) on both models.

## Machines and the //c

`CoreConfig::machine` defaults to `Machine::Custom`, which takes `cpu` and
`iieMemory` as given (`machine` and `burstBoard` come after the first three
members, so the positional `{cpu, timing, iieMemory}` form written before they
existed still compiles and means the same machine). `AppleIIPlus`,
`AppleIIe` (NMOS) and `AppleIIeEnhanced` (65C02) set those two fields;
`AppleII`, the 1977 ][, is the ][+'s board (NMOS, ][+ memory) with its
original ROM and the colour-burst window of the boards before Revision 7.
`loadState` restores into the same configuration, with two exceptions: an
`AppleII` takes a state saved as `AppleIIPlus` (how a host had to name it
before `AppleII` existed), and an `AppleII`, `AppleIIPlus`, `AppleIIe` or
`AppleIIeEnhanced` takes a state saved as `Custom` (a named machine is a
`Custom` with its CPU and memory fixed; libretro-v1.3.1 saved its machines as
`Custom` whenever its Processor option was set). The machine section still
refuses another CPU, another memory or another firmware, so a 65C02 state
does not load into an NMOS machine; the //c and //c+ take no `Custom` state.
A Disk II's firmware is compared byte for byte too, with one exception: a
controller running POM2's own boot page (no `disk2.rom`, or a //c's port),
this release's or an earlier one's, takes a state that carries POM2's own
page of any release for its slot (the page is built for its slot, and a
state does not record where its Disk II sat), and the state's page comes
back with it
(`DiskIICard::sessionIdentityAccepts`; the page changed in 1.3.3).
`AppleIIe` takes the unenhanced //e ROM (`roms/apple2e_unenh.rom`, with
`apple2e_char_us_unenh.rom`), the machine a "65C02 required" check runs on.
`AppleIIc` selects the 65C02 and //e memory, loads a 32 KiB system ROM as a
//c dump (bank 0 at reset; 16 KiB rev-255 dumps load as usual) and plugs the
//c's IOU mouse on port 4: its firmware is in the system ROM, so
`moveMouse`/`setMouse` drive it with no `attachMouse`, which refuses on a
//c. The ROM's IRQ handler integrates the motion, so it moves while the
guest runs with interrupts enabled. `attachMockingboard()` on a //c is the
Mockingboard 4c on the internal connector, whatever slot and model are passed: dormant
until the guest writes into `$C400-$C4FF`, then answering that page — over
the mouse firmware, entry table included — until a power cycle (a Ctrl-Reset
leaves it awake, as MAME's `reset_w` does). Like the real board it has ONE
6522, seen at `$C400` and `$C480`, with both AYs on its port A: program one
AY completely (open, write, close) before the other (docs/dev/audio-mockingboard-4c.md § Mockingboard 4c and 4c+ (one 6522)). Pinned with the 32 KiB rev-0
and 16 KiB rev-255 ROMs. The //c's serial ports are not part of the facade, and
its external SmartPort chain is reached only through `attachHardDisk`.

`AppleIIcPlus` is the //c+ (`roms/apple2cp.rom`): a //c whose mouse firmware
sits at `$C700`, with the MIG, the IWM and the two Sony 3.5" drives its ROM
drives itself; `attachHardDisk` adds the rear port. They answer the SmartPort calls of the next section — unit 0
the internal drive, unit 1 the external one, which joins the chain when a
disk is first put in it — with nothing to attach (`attachSmartPort` refuses).
`bootSlot(5)` is a cold boot through the ROM's own scan, as the application's
slot-5 boot is: internal drive first, the external one when the internal bay
is empty. A Disk II sits in slot 6 from the start, sharing the IWM — the ROM
reads the 5.25" port even with no 5.25" disk — so `insertDisk` works without
`attachDiskII`, and `bootDisk` needs no PROM (`$C600` is the system ROM, as on
the //c). `attachMockingboard()` is the 4c+, the same rule as the 4c, over the
ROM's memory-expansion page. The facade runs it at 1 MHz until
`setAccelerator(Accelerator::ZipChip)` seats its CGGA, which the ROM then
switches on at every reset; drive it with `runVideo` (§ Accelerators and the
clock).
The ROM's slot-6 ProDOS block driver at `$C64E` (the slot-5 SmartPort code
called as slot 6) serves the 5.25" disk. Pinned by `pom2_core_api`: a 3.5"
boot from the internal drive (X = `$50`), and through `$C64E` the numbers of
M.G.'s "Apple IIc Plus: SmartPort Secrets" — STATUS A = `$00`, 280 blocks,
and block 2 read back.

## 3.5" SmartPort

On a //c+ the calls below reach its built-in drives (previous section).
`attachSmartPort(slot)` plugs POM2's block-level `SmartPortCard` with two
`SmartPort35Unit`s (ProDOS drive 1 / drive 2 of the slot) and its **synthetic**
slot ROM; no Liron dump is read. On a ][+ or //e it identifies as a SmartPort
controller, as the Liron does (`$Cn07 = $00`, `$CnFF = $0A`, SmartPort entry
`$Cn0D`), and reports two units, so ProDOS 8 sees drive 1 and drive 2 of the
slot and nothing more; on a //c it identifies as a plain ProDOS block device
(`$Cn07 = $01`, `$CnFF` → driver). `insertSmartPortDisk` takes an
underlying `Disk35Image`: raw ProDOS-order 400/800 KiB media, supported 2IMG
wrappers and GCR WOZ/MOOF captures decoded as blocks. It is not limited to the
800 KiB `.po` used by the API regression. The facade does not enable SuperDrive
MFM/1.44 MB mode and provides no HDV-unit or chain-size setter; its two units
remain distinct from the application's configurable 2–14-unit chain. A volume
of any other size is a hard disk: see the next section.

`bootSlot(n)` checks the card's `$Cn01/$Cn03/$Cn05` boot signature before
resetting, then cold-boots and checks that the ROM is visible on the CPU bus.
A missing signature leaves RAM untouched; failure of the post-reset visibility
check returns `false` after the cold boot. A Disk II left in slot 6 does not
prevent a slot-5 SmartPort boot.

**Timing**: the card has no mechanical model — no seek, no rotation, no motor
spin-up. A block costs exactly the CPU cycles of the slot ROM's 512-byte copy
loop against `$C0n3`, so the same image booted twice reaches the same state on
the same cycle (pinned).

**Writes** to writable block media land in the unit's in-memory image and reach the file on
`flushSmartPortDisk(unit)` (atomic temp + rename), on an insert over the disk,
on an eject, and when the `Core` is destroyed. The facade runs no autosave
thread — it has no threads. The write default follows `MediaWritePolicy.h` like
the Disk II's: writable, unless the image file is read-only or
`POM2_MEDIA_WRITE_DEFAULT=protected`.
GCR WOZ/MOOF captures are write-protected through this block interface; the
application's native-IWM capture writes are a separate path. A failed explicit
flush/eject/replacement reports an error and keeps the outgoing medium mounted.
Flush explicitly when the host needs to observe save errors before destroying
the core. When the destructor's own save fails, the guest's whole disk is
written to a rescue copy, `<name>.guest-<timestamp><ext>` beside the image,
never over it, and the log says where (an error line; nothing is written when
that folder cannot take a file either).

## Inspecting RAM and the keyboard

`read` and `write` are the bus: a read of `$C010` clears the strobe, a read of
`$0400` answers whichever bank the switches select. A harness needs to look
without touching, so these do not go through it.

`readRam(bank, address, out, length)` and `writeRam(bank, address, data, length)`
reach RAM by physical bank, whatever RAMRD, RAMWRT, ALTZP, 80STORE, PAGE2 and the
language card's switches select. They move nothing: no soft switch, no strobe, no
CPU cycle, no bus watch.

| `RamBank` | Addresses | The cells |
|---|---|---|
| `Main` | `$0000-$BFFF` | motherboard RAM |
| `Aux` | `$0000-$BFFF` | auxiliary 64 KiB, //e memory only |
| `LanguageCard1`, `LanguageCard2` | `$D000-$DFFF` | the card's two 4 KiB banks, as `$C08x` names them |
| `LanguageCardHigh` | `$E000-$FFFF` | its shared upper RAM, which has no bank |
| `AuxLanguageCard1`, `AuxLanguageCard2`, `AuxLanguageCardHigh` | the same | the same in auxiliary memory, //e memory only |

A range that is empty or leaves its bank is refused whole, with nothing copied and
the reason in `lastError()`: `$C000` and above are not `Main`, because a program
reaches those addresses through the language card's own names. The `$C000-$CFFF`
I/O space and ROM are not RAM and are not offered. `writeRam` is a debugger's
write. It lands in the cell as a CPU store never could, and neither a card nor the
beam-time video log sees a bus cycle for it; a later `renderFrame` does show it.

`ramRegion(bank)` returns the same cells in place, a pointer and a size, for a
host that maps them rather than copies them: a libretro memory map, an achievement
runtime, a cheat engine. The pointer stays valid for the life of the `Core`, a move
included. `Main` is the 48 KiB below `$C000`, the language card banks are 4, 4 and
8 KiB, and the aux banks are empty without //e memory. A store through the pointer
is `writeRam`'s debugger write.

`keyboardState()` returns the latched character, the strobe and the count of paste
bytes queued behind it, and acknowledges nothing: reading it clears no strobe and
promotes no byte. **A key was taken once `strobe` and `queued` are both clear**,
which a host can wait for under a cycle budget instead of guessing with a delay or
a stable screen. That says the guest cleared the strobe, not what it did with the
key: a program that empties the keyboard before its prompt takes a key too. `queueKey`
takes a byte, so ESC (`$1B`) and RETURN (`$0D`) need no escaping.

## Hard disk

`attachHardDisk(slot)` installs the machine's own hard disk device, with two
empty units:

| Machine | Device | Units | `bootSlot` enters |
|---|---|---|---|
| ][+, //e, `Custom` | `ProDOSHardDiskCard` in an empty `slot` (7 by default), synthetic ROM, no file read | ProDOS drive 1 and drive 2 of the slot | the card's `$Cn00` |
| //c, 32 KiB ROM | two HDV units on the rear SmartPort connector; `slot` is ignored | units of the built-in slot 5 | the //c's own `$C500`, which finds them over the bus |
| //c, 16 KiB rev-255 ROM | the same | the same | the card's page, armed by the boot: this ROM has no SmartPort firmware |
| //c+ | two HDV units on the rear connector, behind its 3.5" drives; `slot` is ignored | numbered by its firmware, below | the ROM's reset scan: the internal 3.5" if it holds a disk, else the rear port |

`hardDiskSlot()` says where it landed, 0 for nowhere. On a //c it plugs a Disk II
in slot 6 if none is attached, because the port is decoded off that card's soft
switches and the firmware's bus probe gets no answer without it. A slot-5
`attachSmartPort` and a //c's hard disk exclude each other: each wants slot 5.

A //c+ numbers its chain from the internal 3.5", device 1 and ProDOS drive 1,
whether or not it holds a disk. So unit 0 is **drive 2** of slot 5, and booting it
hands the boot sector X = `$D0`, which needs the internal bay empty. An external
3.5" (`insertSmartPortDisk(1, …)`) joins the chain before the rear port and takes
drive 2 for itself. A ProDOS driver call then cannot name the hard disk, and
neither can it name unit 1 at any time: those stay reachable by native SmartPort
calls only.

`bootSlot(hardDiskSlot())` boots through that firmware. Nothing is injected into
RAM: the firmware reads block 0 to `$0800` and enters `$0801` with X naming the
slot and drive, and ProDOS and its `.SYSTEM` program take it from there. As for
every `bootSlot`, success means the firmware was entered, not that the guest
finished booting, and an empty unit is the firmware's to report.

**Media.** `insertHardDisk(unit, path)` takes a raw ProDOS-order file (`.hdv`,
`.po`) or a ProDOS-order 2IMG, told apart by the file's magic and never by its
name. A `.2mg` is a container, so it implies no 3.5" geometry. Block order cannot
be detected in a raw file: a DOS-order `.dsk` mounts, and reads as garbage. A
2IMG's data offset and length are honoured, and its header and trailer survive
every write-back. Refused, with the reason in `lastError()`, the file left alone
and the outgoing volume still mounted:

- a file that cannot be read, is empty, or exceeds the 64 MiB read limit;
- a 2IMG whose header is cut short, whose data window leaves the file or overlaps
  its header, whose format is not ProDOS, or whose non-zero block count disagrees
  with its data length (a block count of 0 is accepted);
- a capacity that is not a whole number of 512-byte blocks, or above 65536.

**Capacity.** `hardDiskBlockCount(unit)` is the real size. A ProDOS volume
declares its size in 16 bits, so **65535 blocks** (33 553 920 bytes, last block
`$FFFE`) is the largest one a guest can fully describe, and on it block `$FFFF`
fails with `$27` rather than wrapping. A physical image of **65536 blocks**
(exactly 32 MiB, as real dumps are) is also accepted: its STATUS is held at
`$FFFF`, block `$FFFF` stays addressable, and only `hardDiskBlockCount` reports
65536. 65537 is refused. Nothing is truncated.

**Writes** land in the unit's in-memory volume and reach the file on
`flushHardDisk(unit)` (temp file + rename, whole-file atomic), on an insert over
it, on an eject, and when the `Core` is destroyed or move-assigned over.
`hardDiskUnsavedBlocks(unit)` counts what is pending. Inserting the same file
again saves first and then reads the result. A failed save on a flush, insert,
eject or `setHardDiskWriteProtected` reports the error, leaves the volume mounted
and keeps its blocks pending for a retry; only the destructor has nobody to tell,
so flush first when the host must observe it (what it cannot save goes to a
rescue copy, as for a 3.5" disk above). There is no background autosave:
the facade has no threads, and until a flush the file is exactly as it was. A host
that needs to keep a disk pristine mounts a private copy.

**Protection.** A guest write to a protected volume fails with `$2B`, and neither
the volume nor its file changes. `hardDiskWriteProtected(unit)` reports what the
guest sees, whatever the cause: a locked 2IMG, a read-only file (both found at
mount), `POM2_MEDIA_WRITE_DEFAULT=protected`, or
`setHardDiskWriteProtected(unit, true)`, a sticker that first saves pending writes
and lasts until the volume is ejected or replaced. Lifting the sticker cannot get
past the other three.

**Timing.** There is no mechanical model — no seek, rotation or spin-up — and no
wall-clock input. On the card a block costs the cycles of the slot ROM's copy loop
against `$C0n2`. On a 32 KiB //c it costs the cycles of the firmware's own bus
protocol. One driver READ, entry to return, measured 2026-11-04 and not pinned:
7746 cycles on the card, 19783 on the //c. Run the same script with the same ROMs,
volume and keystrokes, and the guest reaches the same RAM on the same cycle
(pinned, through a real ProDOS boot). Compare cycle counts between the two devices
only knowing this: the difference belongs to the device model, not to the disk.

`pom2_core_hdd` pins all of the above through guest calls: JSR to the entry `$CnFF`
names, and CREATE/OPEN/WRITE/CLOSE/READ through a real ProDOS MLI on a 65535-block
2IMG, with the catalog and data then read back out of the host file.

## Mockingboard and cassette

`attachPhasor(slot)` installs Applied Engineering's Phasor: two 6522s, four
AY-3-8910s and two SSI263s, Mockingboard-compatible until the guest switches
it. Its snapshot carries the registers and timers, so the machine replays
exactly; its synthesis picks up from those registers after a restore, where a
Mockingboard's replays sample for sample. `setMockingboardVolume` sets both
kinds of card.

`attachMockingboard` accepts multiple cards in different empty slots. The
complete audio pull mixes all attached cards; `setMockingboardVolume` applies
to every attached card, not only the last one. The public models are A/C,
Sound II and `MegaAudio` — one of the two Mockingboards a2heaven's MEGA Audio
emulates, whose FPGA 6522 interrupts a cycle late and reads IER, T2 and the
ports differently (docs/dev/audio-megaaudio.md § MEGA Audio (a2heaven) and the card French Touch timed on; attach it in two slots for both); the
desktop card catalogue is not the facade's attachment API.

`saveCassette` passes its path directly to the cassette device: `.wav` selects
WAV and other suffixes select ACI. It does not append a suffix as the desktop
CLI does. Supply `.aci` or `.wav` explicitly when saving through the SDK.

`playCassette()` plays from where the tape stands, as a deck does: after
`stopCassette()` it carries on, and `rewindCassette()` (or `loadCassette`)
goes back to the start.

`cassetteRecords()` reads the loaded program tape the way the Monitor's READ
does, before the guest touches it: each record's bytes and whether its
checksum holds. A record ending in a partial byte reports a failed checksum
even if the last complete byte matches the checksum of the preceding bytes.
A valid 2-byte or 3-byte header followed by a valid program record suggests
an Integer BASIC or Applesoft `SAVE`, respectively. The static
`Core::readCassetteRecords(path, records, error)` does the same from a file
with no machine built, to choose the machine a tape needs (the libretro core
does). An audio-stream tape (`.mp3`, `.ogg`, `.flac`) has no pulse train to
read and gives none.

`attachDriveSounds(folder)` adds the drives' mechanical sounds, from MAME's
floppy samples (POM2's `roms/floppy_samples/`): the 5.25" set for the Disk II,
attached now or later, and the `35_` set for the //c+'s 3.5" drives. They are
timed in emulated cycles and mixed centred by `pullAudio`;
`setDriveSoundVolume` scales them. They are host sound and a snapshot does not
carry them. A host that replays frames turns them off with
`setDriveSoundEventsEnabled(false)` for the frames whose audio it discards,
so each step is heard once, and calls `resyncDriveSounds()` after a restore
to drop what is playing and take the restored motor's state.

`attachPassportMidi(slot)` installs a Passport MIDI Interface (slot 2 by
convention; a //c refuses it). `drainMidi(out)` hands over the bytes the guest
sent since the last call, oldest first; time them by `busTick`, worth
1 / `midiBusHz()` seconds each, never by `cycle` when an accelerator is
seated. A restore drops the bytes not drained yet.

## Rendering

`renderFrame()` paints with `Apple2Display` on the CPU, into a 280- or 560-wide
framebuffer. It shares with the application the class, the memory it reads, FLASH
derived from the emulated frame, and every CPU painter. At construction it runs
`ColorNTSC`, POM2's port of MAME's composite colour table; `setDisplayMode(mode)`
selects any other CPU renderer the application has, and `displayMode()` reads it back.

| `DisplayMode` | Application mode | Width |
|---|---|---|
| `Composite` (default) | `ColorNTSC`, MAME's composite table | 280 or 560 (in any mode: 567, below) |
| `CompositeMedium`, `CompositeSharp` | `ColorCompMedium`, `ColorComp4Bit` | 280 or 560 |
| `CompositeOpenEmulator` | `ColorCompositeOECpu`, the OpenEmulator demodulation on the CPU (with a PAL decoder's delay line on a PAL //e; a //c PAL or a ][ / ][+ on PAL timing sends no PAL signal) | 560 |
| `AppleWinMonitor`, `AppleWinTv`, `AppleWinIdealized` | `ColorAppleWin` and its three sub-modes: AppleWin's Color Monitor and Color TV, and POM2's own saturated variant (the Monitor's luma, chroma ×1.6 — despite its name, not AppleWin's "Idealized" mode, a different renderer) | 560 |
| `MonoWhite`, `MonoGreen`, `MonoAmber` | the monochrome monitors (amber with persistence) | 560 |
| `Rgb` | `ChatMauveRGB`; refused, mode unchanged, without `attachRgbCard()` | 560 |

A //e frame that shows 40-column or single-resolution lines **and** 80-column or
double-resolution ones is 567 dots wide: the second kind starts 7 dots further left
on the real machine. Read `width` on every frame.

`setRgbMonitor(true)` is `setDisplayMode(Rgb)`; `setRgbMonitor(false)` returns to
`Composite`.

The four text lines of a MIXED screen are drawn as each mode does by default:
on an NTSC-decoded machine `CompositeOpenEmulator` and the AppleWin modes
colour them (the machine sends them with its colour burst), the MAME tables
draw them crisp (MAME's own default). The application's CRT Settings ▸ "MIXED
text" choice (coloured everywhere, or crisp everywhere) is the desktop's: the
SDK has no setter for it, and neither has the libretro core.

A PAL //e's picture goes through the monitor's own decoder, and the application
lets the user pick that monitor (CRT Settings ▸ Monitor). The SDK has the same
two settings: `setPalMonitor(PalMonitorModel)` / `palMonitor()` —
`JvcTm1010pn` (the default, the monitor photographed for POM2) or
`PhilipsCm8802` — and `setCrossColour(amount)` / `crossColour()`, the fine
coloured texture a line keeps where the Apple's luminance trap is out: 0 none,
0.5 by default (the model's figure, unmeasured), clamped to 1, a NaN taken as 0.
Both survive a display-mode change, a reset and `loadState` (they are host
settings, not in the snapshot; a Core's machine is fixed at construction) and
act only on a PAL //e in the composite colour modes; the two monitors differ
only where TEXT and graphics share the screen (a shortened or missing colour
burst). The burst gate itself belongs to the board: `CoreConfig::burstBoard`
names it, and its default, `ColourBurstBoard::FromMachine`, takes it from the
machine — `Machine::AppleII`, the 1977 ][, has the window of the boards before
Revision 7, every other machine (`Custom` included) the //e's, the rule the
application's profile switch applies (`ProfileBurstBoard.h`). [B] Sather,
*Understanding the Apple II* pp. 8-5, 8-11 (OCR text): Revision 7 moved the gate, which is
decoded from the video counters, not the CPU. [F] A machine names a model, not
a board revision: the ][ is taken as Revisions 1-6, the ][+ as 7 or later
(`ColourBurst.h`; settled by a board-revision setting). A `Custom` built as the
][ with another CPU names `AppleIIBeforeRevision7` to keep the ]['s picture, as
the libretro core does for its ][ with a 65C02. The board changes only the
picture, so it is not part of a saved state: a state crosses boards (a
`Custom` 65C02 state saved on `AppleIIBeforeRevision7` loads into the same
`Custom` on the //e's board, and draws with that board's gate from then on).

What the SDK does not have is the application's **default** look: the bitstream
demodulated by POM2's OpenEmulator-style GLSL shader, then the CRT glass pass
(scanlines, mask, vignette, phosphor gamma, `CrtEffectStack`). Both need a GL
context.

| Picture | Application | `renderFrame()` |
|---|---|---|
| MAME composite tables | selectable | `Composite`, `CompositeMedium`, `CompositeSharp` |
| OpenEmulator composite | default on the GPU | `CompositeOpenEmulator`, on the CPU |
| CRT glass pass | default | no |
| AppleWin NTSC, monochrome phosphors | selectable | the matching `DisplayMode` |
| Le Chat Mauve RGB | selectable with the card installed | `Rgb` |

The capabilities say the same: `render.cpu-composite` and `render.modes` are present
and there is no `render.crt`. A frame is technical evidence (this mode changed, these
two frames match, this region holds what the guest drew), and in the composite modes
it is close to what a player sees, but the CRT pass is not in it.

## In-memory snapshots

`supportsState()` reports whether the current machine and peripherals support
an in-memory snapshot. `saveState(out)` and `loadState(data, size)` use a
versioned format with firmware and device checks (version 4; versions 2 and 3
still load). The state includes the processor, memory, the video beam's frame
history, keyboard and paddles, speaker phase, Disk II and SmartPort
controllers and mounted media, the Mockingboard's synthesis and register queue
(the Sound II's SSI263 included), the registers of the Phasors and of the
Passport MIDI card, Le Chat Mauve, the mouse, the No-Slot Clock,
the socket accelerator, on a //c Plus its IWM, MIG, Sony drives and 3.5"
media, and a hard disk in unit 0 once `setHardDiskStateBase(original)` names
the image it was copied from: the state then carries only the blocks that
differ from that original, and a restore reads back from it only the blocks
it must put back. E-Z Color, a //c's rear-port hard disk, an attached hard disk
that is empty, has no base image or holds a volume in unit 1, and active
cassette sessions are currently outside this API.

Restored media are detached from host files. A frontend that manages private
working copies may pass the trusted path of each copy to
`loadState(data, size, backings)`: `disk[0]` and `disk[1]` for the Disk II's
two drives, `smartPort` for SmartPort unit 0 or the //c Plus's internal drive.
The older form takes drive 0 and the SmartPort unit. SmartPort write-back after
restore is supported for sector-based disks. A restore can move a working
copy's in-memory state before or after guest writes. A subsequent explicit
write-back commits the restored timeline through the normal atomic disk path.

## RamWorks

`setRamWorksBanks(banks)` puts an Applied Engineering RamWorks III in a //e's
auxiliary slot, before `loadRom` (it clears auxiliary memory): 1 bank is the
stock 64 KiB card, 4 to 128 the card's 256 KiB to 8 MiB. The guest selects a
bank at `$C073`. Snapshots carry every bank, which makes an 8 MiB state about
10 MiB; `ramRegion(Aux)` is the bank selected now.

## Accelerators and the clock

`setAccelerator(model)` seats a Zip Chip (4 MHz from reset, 0.67 to 4 MHz
by its `$C05D` register) or a FASTChip (up to 16.6 MHz) in the 6502 socket
of a //e (any machine with //e memory, a `Custom` one included); on a //c
Plus, `ZipChip` is its built-in CGGA, fast from reset. A ][, a ][+ or a
`Custom` without //e memory takes the Zip Chip, as its manual documents, and
refuses the FASTChip, which its maker supports on a //e only. The Zip Chip is a 65C02:
on a ][, a ][+ or an unenhanced //e the guest runs 65C02 code while it is
seated, and the configured CPU (the one a saved state is checked against)
does not change. A plain //c takes the Zip Chip (its manuals document it)
and refuses the FASTChip. The guest then runs faster than the beam,
and `runVideo(videoCycles)` is the call that keeps them apart: it runs that
much beam time, sizing each slice from the speed the guest selects, and tells
every clocked device (speaker, cards, drives, the beam) the speed, as the
application's frame loop does. Without an accelerator it is `run`.
`cpuSpeedMultiplier()` reads the speed.

`attachNoSlotClock(startEpoch)` puts a DS1216E under the ROM. With a start
time it runs from beam time, not the host's clock: a replayed or restored
machine reads the same date, which a netplay or a rewind needs. The start is
part of the snapshot like the RAM: a restore takes the state's, so a state
saved in an earlier session resumes on its own date. A start of 2^40 seconds
or more is refused, by the call and by a restore.

## Delivery

`tools/package_core_sdk.sh <build-dir> <out-dir>` makes one
`pom2-core-sdk-v<version>-<host>.tar.gz`, for `darwin-arm64` or `linux-x86_64`:

- `include/pom2/core.hpp`, `lib/libpom2_core.a` and `lib/cmake/pom2_core/`;
- the conversion package below;
- this document;
- `MANIFEST.json`: version, commit, host, capabilities, system dependencies, and
  the SHA-256 of every other file in the tarball.

Its commit and capabilities come from running the installed archive, so they
describe those bytes. It refuses a tree with uncommitted changes unless given
`--allow-dirty`, and the manifest then says `-dirty`. Releases attach no SDK
tarball: run `tools/package_core_sdk.sh` to produce one.

`Core::sdkInfo()` gives a running host the same three facts. `commit` is re-read on
every build, with `-dirty` for uncommitted changes and `unknown` outside a Git
checkout. A capability name is added with its API and never reused:

| Capability | API |
|---|---|
| `cassette` | `loadCassette` and the transport |
| `cassette.records` | `cassetteRecords`, `readCassetteRecords` |
| `accelerator` | `setAccelerator`, `runVideo`, `cpuSpeedMultiplier` |
| `disk2` | `attachDiskII`, `insertDisk`, `bootDisk` |
| `drive.sounds` | `attachDriveSounds`, `setDriveSoundVolume` |
| `ezcolor` | `attachEzColor` and its calls |
| `harddisk` | `attachHardDisk` and its calls |
| `harddisk.states` | `setHardDiskStateBase` |
| `keyboard.state` | `keyboardState` |
| `machine.ii` | `Machine::AppleII` |
| `machine.iic`, `machine.iicplus` | `Machine::AppleIIc`, `Machine::AppleIIcPlus` |
| `midi.passport` | `attachPassportMidi`, `drainMidi`, `midiBusHz` |
| `mockingboard` | `attachMockingboard` |
| `mouse` | `attachMouse`, `moveMouse`, `setMouse` |
| `noslotclock` | `attachNoSlotClock` |
| `phasor` | `attachPhasor`, `phasorAttached` |
| `ramworks` | `setRamWorksBanks`, `ramWorksBanks` |
| `provenance` | `sdkInfo`, `sha256`, `sha256File` |
| `ram.banks` | `readRam`, `writeRam` |
| `ram.regions` | `ramRegion` |
| `render.cpu-composite` | `renderFrame`, as § Rendering describes |
| `render.modes` | `setDisplayMode`, `displayMode` |
| `render.pal-monitor` | `setPalMonitor`, `palMonitor`, `setCrossColour`, `crossColour` |
| `render.rgb-monitor` | `setRgbMonitor` with a Le Chat Mauve card |
| `rgbcard` | `attachRgbCard` and its calls |
| `smartport35` | `attachSmartPort` and its calls |
| `state.memory` | `supportsState`, `saveState`, `loadState` |

**System dependencies**, for linking: libslirp when the build found it (no zlib);
resolv (iphlpapi on Windows) for the host DNS; CoreAudio, AudioToolbox,
AudioUnit and CoreFoundation on macOS, or libdl, pthread and libm on Linux.
`find_package(pom2_core)` finds Threads and, when the archive carries it,
libslirp; the system libraries come with the link interface. miniaudio opens no device on a headless run.

**Paths**: give the SDK absolute paths for media and their working copies.
A write-back recognises the file it wrote last by its path; a relative path
resolved after the host changed its working directory names another file.

**MSVC runtime**: the SDK is built with the static runtime (`/MT`,
`POM2_WIN_STATIC_RUNTIME`, ON by default). `find_package(pom2_core)` sets
`CMAKE_MSVC_RUNTIME_LIBRARY` to match for the targets created after it, unless
the project already chose one (then it warns if the two differ: `/MT` and
`/MD` objects do not link together, LNK2038).

**ROMs**: none ship, and the facade reads no file it was not handed.

| Machine | `loadRom` | `loadCharacterRom` |
|---|---|---|
| `AppleII` | `apple2o.rom` | `apple2_char.rom` |
| `AppleIIPlus` | `apple2p.rom` | `apple2_char.rom` |
| `AppleIIe` | `apple2e_unenh.rom` | `apple2e_char_us_unenh.rom` |
| `AppleIIeEnhanced` | `apple2e.rom` | `apple2e_char.rom` |
| `AppleIIc` | `apple2c-32Kv0.rom` or `apple2c-16K.rom` | `apple2e_char.rom` |
| `AppleIIcPlus` | `apple2cp.rom` | `apple2e_char.rom` |

The hard disk, SmartPort and E-Z Color take no ROM. A Disk II's are optional
(`disk2.rom`, `diskii_p6.rom`); `attachMouse` reads `mouse_341-0270-c.bin` and, for
the MCU model, `mouse_341-0269.bin`. `tools/fetch_test_media.py` is how this
repository's tests get them.

**Recording what ran.** A test records `sdkInfo()`, `sha256File` of each ROM and
volume, taken before mounting since a volume changes as the guest writes, and
`sha256` of `readRam` for the program in memory.

## Image conversion package

`pom2_imageconv` is the conversion half of `hgrpaint`, plus the folder-to-volume
builder. Neither owes anything to the emulator: a program that turns images into HGR
or DHGR pages, or puts them on a ProDOS volume, needs this and no POM2 checkout.

```bash
cmake --build build --target pom2_imageconv pom2_prodosvolume
cmake --install build --prefix /tmp/pom2-sdk --component pom2_imageconv_sdk
```

```cmake
find_package(pom2_imageconv CONFIG REQUIRED)
target_link_libraries(my_converter PRIVATE POM2::imageconv)
target_link_libraries(my_volume_tool PRIVATE POM2::prodosvolume)
```

The target's include paths give `"hgrpaint/HgrConvert.h"`, `"hgrpaint/HgrPaintModel.h"`,
`"Cam16.h"` and the bundled `"stb_image.h"` and `"stb_image_write.h"`; `POM2::prodosvolume`
gives `"ProDOSVolume.h"`. Those are the names a tool compiled against the sources
uses. It has no dependency beyond C++17.
`decodeImageFile`, declared in `HgrConvert.h`, is not in the archive: decode
with the bundled `stb_image.h`. Its
API follows the sources and carries no stability promise of its own; version
compatibility is `SameMinorVersion`, as for the core. It runs in CI as the
`pom2_imageconv_consumer` ctest, from `examples/pom2_imageconv_consumer/`.

## What ships

- **`pom2_core`**, a static archive built from `POM2_CORE_SOURCES`, with
  **`POM2::core`** as its in-tree alias. `EXPORT_NAME core` makes the *installed*
  package spell it `POM2::core` as well, not `POM2::pom2_core`.
- **`install(EXPORT pom2_coreTargets ... NAMESPACE POM2::)`** plus a
  `configure_package_config_file` / `write_basic_package_version_file` pair, so
  `find_package(pom2_core)` works against an install tree. Version compatibility
  is `SameMinorVersion`.
- Everything is one install **component**, `pom2_core_sdk`: `cmake --install
  --component pom2_core_sdk` gives a consumer the archive, the headers and the
  package files and nothing else — no ROMs, no fonts, no emulator binary. The
  conversion package is its own component, `pom2_imageconv_sdk`, and
  `tools/package_core_sdk.sh` delivers the two together (§ Delivery).
- **`examples/pom2_core_consumer/`** is a standalone project (its own
  `CMakeLists.txt` + `main.cpp`) that `find_package`es the installed package and
  links `POM2::core`. It runs in CI as the **`pom2_core_sdk_consumer`** ctest,
  which tests the export contract. It is deliberately excluded from
  `tools/coverage.sh`: it links a separate project against the installed archive
  with plain flags, which cannot work against an instrumented build, and it measures the
  export contract rather than POM2's code.
- `pom2_core_test` is the same source list built for the test binaries. When
  libslirp is found it carries `POM2_HAVE_SLIRP` alongside `pom2_core`, so the
  tests and the SDK compile the network backend that actually ships rather than
  its stub.

## What is deliberately not here

For the installed-consumer recipe, see [Building a consumer](#building-a-consumer).

- **No shared library, and no stable ABI.** `pom2_core` is a static archive
  compiled by the consumer's toolchain against the same C++17 headers. There is
  no versioned `.so`/`.dylib`/`.dll`, no symbol-visibility map, and no promise
  that two POM2 releases are binary-compatible — `SameMinorVersion` on the
  package file is a *source*-compatibility statement.
- **No C API and no language bindings.** The facade is C++17 only.
- **No package-manager recipe.** There is no vcpkg port, Conan recipe or system
  package for `pom2_core`; `vcpkg.json` in the root describes POM2's own
  dependencies, not a published POM2 package.
- **No registry of external consumers and no compatibility matrix.** That does
  not prove no external user exists. Until one appears, the policy stays: one facade, one archive, source
  compatibility, and the consumer example as the only contract that must keep
  passing.

## Building a consumer

After configuring POM2 using the [build guide](USER-GUIDE.md#build-from-source),
build and install only the SDK component, then configure the standalone example:

```sh
cmake --build build --config Release --target pom2_core --parallel 3
cmake --install build --config Release --prefix /tmp/pom2-sdk --component pom2_core_sdk
cmake -S examples/pom2_core_consumer -B /tmp/pom2-core-consumer -DCMAKE_PREFIX_PATH=/tmp/pom2-sdk
cmake --build /tmp/pom2-core-consumer --config Release
```

Use writable staging paths appropriate to the host. The example links
`POM2::core` through `find_package(pom2_core CONFIG REQUIRED)` and needs no
ROM to exercise basic RAM, stepping, framebuffer and audio API calls. Loading
and booting actual Apple II software requires the embedding host to supply
its firmware and media through the facade.

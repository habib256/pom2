# Backlog — Parked projects

[Planning index](../../TODO.md) · [Scope decisions](../decisions/project-scope.md)

States, the recheck before acting and the rule for frozen work: [README.md](README.md#task-lifecycle).

## Task index

| Task | Priority | State | Subject |
|---|---|---|---|
| [PARKED-001](#parked-001) | 🧊 | Frozen | The MAME `a2bus` backlog — what is worth porting, and why. |
| [PARKED-003](#parked-003) | 🧊 | Frozen | Bare-metal Raspberry Pi edition (Circle, no Linux) |

<a id="parked-001"></a>

## PARKED-001 — The MAME `a2bus` backlog — what is worth porting, and why.

**Priority:** 🧊 · **State:** Frozen.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1582).

- 🔵 **The MAME `a2bus` backlog — what is worth porting, and why.** *(survey,
  not a task)* <a id="a2bus-backlog"></a>The Workstation Card cost what it did
  **because MAME does not have it**. That is the criterion for everything
  below: a card MAME already models is a port with an oracle; a card it does
  not is reverse engineering. `src/devices/bus/a2bus` crossed against POM2's
  actual gaps:

  **The four that earn their keep.**

  - ✅ **Videx VideoTerm** (`a2videoterm`) — done, catalog key `videoterm`
    → [DEV § Videx Videoterm](../dev/card-videx-videoterm.md#videx-videoterm-videxvideotermcard-and-the-card-monitor).
    Left: the other MAME character sets as a setting
    ([DISPLAY-013](display.md#display-013)), and the cousin `suprterminal`, which
    the `CardVideoSource` seam was shaped to take (`a2ultraterm` shipped as
    catalog `ultraterm`).
  - ✅ **Mountain Computer Music System** (`a2mcms`) — **done 2026-12-28**,
    catalog keys `mcms1` and `mcms2` in consecutive slots, from the card's
    manual where MAME differs → [DEV § MusicSystem](../dev/card-mountain-musicsystem.md#mountain-computer-musicsystem).
    Left: the light pen, and the alphaSyntauri keyboard card that would make
    its software playable.
  - ✅ **E-Z Color Graphics Interface** (`ezcgi`) — done, catalog `ezcolor`
    → [PARKED-002](#parked-002).
  - ✅ **Applied Engineering TransWarp** (`transwarp`) — done, `TranswarpCard`,
    pinned by `transwarp_card`. It has no cache but a bus watcher that drops to
    1 MHz around slot and paddle accesses, and its own RAM (`TranswarpCard.h`
    § The 1 MHz cycles); it decodes nothing slot-relative: `$C072`/`$C074` are
    global, hence a bus snoop hook rather than a device-select handler.

  **Quick wins, a few hours each.**

  - ✅ **4play** (`FourPlayCard`, pinned `fourplay_card`: one byte per player, no
    shift register) and **SNES MAX** (`SnesMaxCard`: a serial controller, so the
    card clocks a latch/shift protocol). Both are modern homebrew: their value is
    the current Apple II scene (and `pom2adventure`), not a period catalogue.
  - **TimeMaster H.O.** (`timemasterho`) — the other common clock beside the
    ThunderClock+ POM2 already has.
  - ✅ **Apple Parallel Interface Card** (`a2pic`) — done, `AppleParallelCard`,
    catalog key `pic` (ROM-gated), with the 1981 Grappler (`grappler1`); pinned by
    `parallel_cards`.
  - **Memory Expansion Card / RamFactor** (`a2memexp`) — the Memory
    Expansion Card is done (catalog `slinky`, CARDS-009); **RamFactor** is
    what is left: same register model, no ROM shipped.

  **Heavier, only if the appetite is there.**

  - **High-Speed SCSI** (`a2hsscsi`; the Rev C shipped, CARDS-006) — fidelity
    rather than capability, since CFFA and the synthetic HDV already cover
    the need. The point would be running software that talks to the real
    card.
  - **The Mill** (`a2themill`) — a 6809 coprocessor, OS-9 on an Apple II.
    Same shape as the Workstation Card, so **`Memory::ForeignBus` is already
    there for it** (PERFORMANCE § 9).
  - **PC Transporter** (`pc_xporter`) — a whole 8086. MAME has it; it is a
    project in itself.

  **Deliberately skipped.** LANceGS (two Ethernet cards already), the Z80
  variants (`softcard3`, `titan3plus2` — the Microsoft SoftCard covers them;
  `a2applicard` shipped anyway on request, 2026-10-31, catalog `applicard`), IEEE-488, ComputerEyes, and the modern storage cards (`a2sd`,
  `booti`, `sider`) that FujiNet + CFFA + HDV already cover.

  **What a hardware archive adds that MAME does not.** Not schematics —
  **DIP-switch and jumper positions with their meanings**. That is exactly
  what POM2 already models for the Grappler+ (its seven printer-type
  positions) and the SSC (its two blocks), and for a Videx or a TransWarp it
  is the source MAME lacks.

<a id="parked-002"></a>

## PARKED-002 — E-Z Color / TMS9918 card

**State:** Done 2026-10-31 as catalog `ezcolor` → [DEV § E-Z Color](../dev/card-ezcolor.md#e-z-color-graphics-interface-tms9918a). Left out: the V9938 / V9958 variants. The VDP is a copy of POM1's, so a silicon fix is owed in both trees and nothing flags the omission.

<a id="parked-003"></a>

## PARKED-003 — Bare-metal Raspberry Pi edition (Circle, no Linux)

**Priority:** 🧊 · **State:** Frozen — a good idea, not the moment (user,
2026-11-13).

**Scheduling condition:** an explicit request. Start with the spike below; it
decides whether this is weeks or a rewrite.

**Evidence:** survey of 2026-11-13. Sources read: BMApple2 at `6e59565e50`
(v0.4.4), Circle at tag `Step51.1.1` (`7a81e1b480`), the circle-stdlib README
at `4fbab627a8`.

**The idea.** Boot a Raspberry Pi straight into POM2, with no operating
system, the way [BMApple2](https://github.com/jhonnaker1/bmapple2) does for
KEGS (and BMC64, BMA800XL, BMCoco for their machines). The SD card holds one
`kernel.img` the Pi firmware starts directly.

**What it buys — and what it does not.**

- Boot in 1-2 s; power off without a shutdown.
- No system stutter: the governor ramps, IRQ contention and swap hitches that
  `packaging/raspberry/pi_tuning.sh` fights simply do not exist.
- HDMI driven at the machine's own rate (BMApple2 runs the Pi 4/5 at the
  IIgs's exact 59.92 Hz) — for POM2, **50.08 Hz for the PAL profiles**, so
  French Touch rasters land on a locked display instead of a 60 Hz one.
- **Not raw speed.** Same code, same CPU, same compiler: the PGO core already
  does 3000 frames in 0.212 s on a Pi 4 ([PERFORMANCE § 5](../PERFORMANCE.md#5-the-build-recipe-pgo--lto)).
  Bare metal can even be slower by default: BMApple2 0.4.0 found the firmware
  left the ARM at 600 MHz until the kernel asked for the full clock.

**Shape.** A *port* around `pom2_core`, not POM2 whole — the shape of
BMApple2's `src/port/` around an unmodified KEGS:

- `pom2_core` (199 sources) has no GL and no ImGui, `pom2_headless` already
  runs it with no window, and `Apple2Display` / `AppleWinNtsc` / the OE-CPU
  demodulator render on the CPU into a framebuffer.
- BMApple2's Pi layer (Circle kernel, framebuffer, HDMI sound, Pi 4/5 KMS and
  V3D drivers) is GPL-3 like POM2; check its `docs/THIRD_PARTY.md` file by
  file before taking any (parts are BMC64's Apache 2.0).
- A small F10-style menu (machine, media, slots, monitor) replaces the ImGui
  UI. Out of the first version: the debugger, the Paint editor, the AI control
  server, URL/TNFS media, networking.

**What Circle gives and what blocks.**

| Need | Status |
|---|---|
| `std::thread`, `std::mutex`, `std::condition_variable`, `std::filesystem` | circle-stdlib with **libc++** (`--libcxx`, clang), labelled *experimental* by its README. Its threads run on Circle's **cooperative, non-preemptive** scheduler. |
| The CPU worker (4096-cycle chunks under `stateMutex`) | Must not rely on preemption. Model it as BMApple2 does: emulation alone on core 1 (Circle's multi-core support), I/O and USB on core 0. |
| Sound (`AudioDevice`, miniaudio today) | One class to re-seat on Circle's HDMI / PWM / I2S sound devices. |
| Files (SD card) | Circle's FatFs; autosave and the atomic commit (`AtomicFileReplace.h`) must hold on FAT32 with power cut at any time. |
| Input | Circle's USB HID keyboard, mouse and gamepad drivers. |
| GPU shaders (OE composite, CRT stack) | **No GLES under Circle on Pi 4/5** (only Pi 1-3, through the VideoCore firmware). CPU render paths first; BMApple2's own V3D driver later, for the CRT pass. |
| Network | Circle's own TCP/IP stack and an experimental POSIX socket layer; out of scope at first. |

**Spike (first step, about a day).** Configure circle-stdlib with
`--libcxx`, build `pom2_core` against it, and list what breaks. Then start
the CPU worker on core 1 and paint one frame through the Circle framebuffer.
The list decides the size.

**Cheaper alternative, to weigh before starting.** A minimal Linux
(Buildroot) booting straight into POM2 with a reserved core (`isolcpus`,
`SCHED_FIFO`): 3-5 s to the first frame, and it keeps Mesa's GPU shaders,
threads, the network and the full UI. Less instant and less deterministic
than bare metal, for a fraction of the work.

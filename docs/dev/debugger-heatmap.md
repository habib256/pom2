# Memory heatmap: recording, cost, and the French Touch original

What does the heatmap record for each byte, what does it cost, and where does it differ from AppleWin FT's?

Files: `src/MemoryHeatmap.h/.cpp` (the recorder, fed by the core), `src/CycleMonitor.h`, `src/MemoryWatch.cpp`, `src/memoryheatmap/` (the window: [debugger-heatmap-window.md](debugger-heatmap-window.md))

Tools ▸ Memory Heatmap (UI-022). The tool is fenarinarsa's (Cyril Lambin), written into French Touch's AppleWin fork in
2020: github.com/Fr3nchT0uch/AppleWin, branch `extended_debugger` (v1.29.15v100FT), **read at commit
`52ddd0214ad269fc9838572ec0cbf1c9563b8601`**: `source/Debugger/Debugger_Heatmap.cpp`, `source/CPU/cpu_heatmap.inl`,
`source/MonitoringCard.{h,cpp}`, `IOWrite_C06x` in `source/Memory.cpp`; help page `help/dbg-extended.html`. Upstream
AppleWin carries only the empty stubs of `cpu_heatmap.inl` (`// todo`). Owner's brief (2026-11-28): exhaustive against FT,
easier to use, calm to look at, able to pin down one byte.

## Kept as FT draws it ([D] FT @ 52ddd021)

- One 256 × 256 map per 64 KB bank, one pixel a byte and one row a page, MAIN and AUX side by side, **$0000 at the bottom**
  (a toggle gives a hex dump's order). Writes red, reads blue, executions green, fading with age, over a background lit by
  the bits set in each byte (FT's `popcount` table: 0 for $00, else `(7 + bits) << 2`).
- The language card's $D000 **bank 1 in the $C0-$CF rows**, bank 2 in $D0-$DF, where `Memory::lcPhysical` / `auxPhysical`
  keep it too.
- Rails beside each map: **blue where the CPU reads now, red where it writes now, both mixed**, and **white on the pages
  the video shows** (text / lo-res 1 or 2, hi-res 1 or 2, in AUX too for 80 columns, DLGR and DHGR; 80STORE shows page 1).
- Two bars under the map, driven by its "Monitoring Card".

## FT's "Monitoring Card": four write-only soft switches (`CycleMonitor.h`)

There is no card: `IOWrite_C06x` sends four addresses to `CMonitoringCard`. French Touch's demo code brackets its frame
work with them.

| Write | Effect | FT draws |
|---|---|---|
| `$C067` | start a section | section bar: ≤ 1 frame green `0x0000DD00`, width ∝ cycles / frame; ≤ 4 frames orange `0x000077FF` on a 4-frame scale, a tick at each frame; else red `0x000000FF` on an 8-frame scale (Win32 COLORREF is `0x00BBGGRR`) |
| `$C066` | stop it | |
| `$C069` | start the IRQ span | IRQ bar: light blue `0x00FF7000` ∝ the last span / frame |
| `$C068` | stop it | |

- POM2 reads the protocol by **observing** the write in the heatmap's own sink (`MemoryHeatmap::noteHeatWrite`, one
  compare; writes from $C000 up already take `memWriteSlow`, and the sink exists only while the window is open). The machine
  is untouched: `Memory::softSwitchAccess` drops every write to $C060-$C06F, and a READ of $C066 / $C067 stays the paddle
  read (pinned). No other claimant takes those writes (FASTChip $C06A-$C06F, Zip Chip $C05A-$C05F; $C068 mirrors the
  cassette input on READ only).
- Figures: last / min / max / mean / count for sections and IRQ spans, the IRQ cycles closed inside the last section, a
  120-span history, stops with no start. Drawn as FT draws them, with cycles, % of a frame, lines = cycles / 65, and in the
  side panel's *Cycle monitor*.
- POM2's own [interrupt load per frame](debugger-profiler.md) stays beside it: measured from each interrupt's entry to the
  RTI that restores the stack, every handler, no marker, while FT's IRQ bar shows only the last bracketed span.

## Where POM2 differs, and why

| | AppleWin FT @ 52ddd021 | POM2 |
|---|---|---|
| When it records | only in the debugger's stepping modes (`Cpu6502_debug`; G / GC / GG) | whenever the window is open, at full speed |
| Fade clock | `0x1FFFF` instructions (`Heatmap_X` bumps the clock) | emulated frames (the beam's clock, `Memory::videoNow() >> 8`), a slider 1-1500: the same at 0.1 %, at x4 and under an accelerator (the CPU counter would age a //c+ four frames a frame) |
| Fade curve, colours | linear; pure red / green / blue **ORed** over the grey: `r = W \| bg`, `g = X \| B>>1 \| bg`, `b = B \| bg` | `heatview::Palette::Ft` does exactly that (pinned bit for bit, kept as the reference, not offered in the window). POM2's palette softens the hues and ADDS them (two kinds mix), keeps an 18 % floor so a fading byte stays visible, draws FT's grey at ~60 % with a cool tint, and flashes the freshest accesses toward white; a short glow |
| Execution | the opcode byte only (operand fetches bypass the `READ` macro) | every byte of the instruction; its own fetches are not data reads |
| Banks | MAIN + AUX (no RamWorks) | + every RamWorks bank (a plane allocated on its first access), + a **ROM & I/O** column ($C000-$FFFF by CPU address) at the far right |
| $D000 bank 2 vs ROM | mixed in the $D0-$FF rows | apart: the LC's banks in MAIN/AUX, the ROM in its own column |
| Who | every access; a Z80's reads / writes as the 6502's | the debugger's own pokes left out (`Memory::setUnattributedAccess`); a card's processor holding the bus is **DMA, amber**, and so is the Premium SoftCard //e's Z80, which works on the aux RAM without the bus and reports each access itself (`Memory::noteAuxCardAccess`, one pointer test on its path while the map is closed; its DRAM under the text page filed at aux `$0400-$07FF`, as the 6502's flipped accesses to it are) |
| Rail sampling | one address per region: $0000 ($00-01), $0200 ($02-03, $08-1F, $60-BF), $0400 ($04-07), $2000, $4000, $C000/$D000 ($C0-CF lit for LC bank 1), $D000, $E000 | `Memory::debugBank` for every page: the same answer region by region, exact where a region is split |
| Rail placement / colours | MAIN's on its right, AUX's on its left, facing; read `0x00FF7000`, write `0x000000FF`, ORed | right of each column; FT's colours with the FT palette, POM2's hues otherwise |
| Aux text rail | `(TEXT && 80COL) \|\| ((GR \|\| MIXED) && DHIRES)` | `80COL && (TEXT \|\| MIXED \|\| (GR && DHIRES))`: mixed-mode 80-column text is lit, DHIRES without 80COL is not, as POM2's display reads |
| Aux hi-res rail | DHIRES | DHIRES and 80COL, as POM2's display reads it |
| Monitor stamps | `g_nCumulativeCycles` as it stands: `IOWrite_C06x` does not call `CpuCalcCycles(nExecutedCycles)` first, as AppleWin's own handlers do | the write's own bus cycle (`Memory::accessCycle`): two stores 55 cycles apart read 55 (pinned) |
| Monitor frame | `NTSC_GetCyclesPerFrame()` (17030) on every machine | the machine's frame (17030 NTSC, 20280 PAL), in **video** cycles so an accelerator does not inflate the share |
| Stop with no start | measured from a stale start | counted apart, not measured |
| IRQ "total" | `elapsedInterruptCyclesTotal`, reset by each IRQ START: always the last span | the IRQ cycles closed inside the last section |
| Split view ("SHOW3/SHOW4", an extra pane on TEXT1 / HGR2 / DHGRX…) | the heatmap shares a 4-pane split view | not here: the Page Inspector (TEXT / GR / HGR / DHGR / DLGR, page 1 / 2, the page on screen or the one not displayed, FT's "X" pages, two side by side) and the Beam Inspector's pages as fetched do that job |

## Recording (`MemoryHeatmap.h`)

- Per physical byte of each plane: the stamp and the count of its last read, write, execution and DMA access, and for reads
  and writes the PC and bank of the instruction and the bank of the access (~2.8 MB a plane).
- `HeatData::locate(addr, bank)` files an access under its plane and physical offset from `Memory::debugBank`'s answer (an
  `AuxA15` one, a Premium SoftCard //e's flipped aux access, through `pom2::physicalCell` to the cell it reaches);
  `cpuAddress(plane, phys)` is the inverse (pinned over every plane), used by a breakpoint armed from the map.
- **The ROM & I/O plane's bank is *any***: it holds every bank that answers at `$C000-$FFFF` (`rom0` / `rom1`, a card's ROM,
  a card holding INH, the dropped writes), and no qualifier covers it: `rom0` would miss a //c's other bank, and a BPMW
  would never fire (a write there is `ignored` or language-card RAM, never `rom`). So a breakpoint armed from that column is
  on the address alone, and at `$D000-$FFFF` also stops on the language card's RAM; its tooltips and status message say so.
- Memory reports every read and write; the Debugger every instruction about to run (`noteHeatExec`, with the bank it
  resolved, offered only **after** the breakpoint decision), every retirement and interrupt entry, and the DMA span.
- **Executed means it ran**: the offer only names the instruction (who makes the accesses, which bytes are its own fetches);
  its bytes are marked executed when it retires, and an interrupt taken in its place drops the offer. Marked on the offer,
  a breakpoint stop would count twice and every IRQ would add a phantom execution. A hook that reports no retirement
  (`pom2_bench`'s) has each offer committed by the next.

**Time jumps**

- Rewind scrubbing swaps per-cell deltas between adjacent heat checkpoints and restores their interrupt load and monitor.
  Only touched bytes are saved, once per frame; the retained history has its own 32 MiB limit. A seek outside that interval
  shows an empty map until returning to a recorded frame; running from there starts a new history.
- A restore (session, snapshot, quick slot) clears the map, the interrupt load and the monitor at once, whichever way it
  moves the clock: `Memory::setCycleCounter`, which in the machine only a restore calls, tells the sink
  (`noteHeatMachineRestored`). Forward matters too: an open $C067 section or interrupt handler would be charged to the
  loaded program.
- A landed Step Back / Run Back is an instruction replay and restores under the replay mute, so it clears at the next event
  (access, offer, retirement, interrupt entry), when the 6502's cycle counter is found lower than at the last one. Judged on
  that counter, not on the 256-cycle stamp (a one-instruction step usually stays inside one) nor on the beam's clock, which
  under an accelerator runs slower than the CPU (at the //c+'s 4x half of the 2-cycle instructions leave it on the same beam
  cycle).

**Clear and Freeze.** Clear zeroes MAIN, ROM and AUX 0 in place and *releases* the RamWorks planes: with an 8 MB RamWorks
all touched, filling 130 planes is ~357 MiB written with the lock held, on the CPU thread after a rewind. They come back on
their next access. `HeatData` is copyable, but Freeze copies only the
planes drawn (`copyPlanesInto`, its memory allocated and touched with the lock released) and the monitor's figures, while
the machine and the recording go on; a column moved to another bank while frozen shows that bank empty.

## Free while not drawn

- `EmulationController::setHeatSink` attaches it on the frame the window is drawn and detaches it on the frame it is not:
  closed (the recording is freed), collapsed, a dock tab behind another (ImGui's `Begin` returns false) or kiosk mode
  (`MainWindow` calls `MemoryHeatmap_ImGui::suspend`). The panel is drawn every frame for that edge; the MainWindow
  destructor detaches too.
- Not drawn but open, the recording is kept detached and **cleared when the window shows again**: a map with a hole in it
  must not pass as live (a frozen picture stays frozen and says so).
- Attached, it diverts every access through the [watchpoint mechanisms](debugger-breakpoints.md): `readDivert_` folded into
  memRead's gates, `writable[]` cleared below `$C000` (`ramWritable()` then reports RAM below `$C000` as writable). Every
  restore path of `writable[]` (a write watch disarmed, the aux shadow, the video write log, a TransWarp's write-through,
  the heatmap itself) leaves a byte diverted while any of the others still holds it (`writeHeldDiverted`). `memReadSlow` /
  `memWriteSlow` hand the diverted accesses to `MemoryWatch.cpp` (`noteDivertedRead` / `noteDivertedWrite`).
- Closed: hashes identical (`pom2_bench` `ram=` with and without `--heatmap`; `check_bench_identity` 4 workloads).

**Open**, M1, medians of five, 300 frames (~30-49× real time):

| Measured | //e with rendering | ][+ without |
|---|---|---|
| 2026-11-28 morning, quiet machine | 0.030 s → 0.105 s (3.5×) | 0.024 s → 0.099 s (4.1×) |
| 2026-11-28 afternoon, with the monitor, load average 13-19 | 0.047 s → 0.157 s (3.3×) | 0.039 s → 0.154 s (3.9×) |

## Tests

`memory_heatmap`: a program clearing HGR page 1 lights exactly `$2000-$3FFF`, in MAIN, and in AUX under RAMWRT; the two
$D000 banks, ALTZP, ROM, I/O and a RamWorks bank each in their plane; debugger pokes left out, DMA apart, counts, interrupt
load; an instruction stopped at a breakpoint and resumed, and one an IRQ pre-empted, executed once each, on the real debugged
loop; Clear releasing a RamWorks plane and Freeze copying only the planes drawn; locate / cpuAddress inverses; detach, time
jump, Freeze, the watchpoints; a 6502 program timing itself between $C067 / $C066 and $C069 / $C068 to the cycle, a read of
$C066 ignored, min / max / mean, an IRQ inside a section, a stop with no start, FT's bars and scales. Its drawing cases:
[debugger-heatmap-window.md](debugger-heatmap-window.md). `pom2_bench --heatmap` attaches the recording with a minimal hook.

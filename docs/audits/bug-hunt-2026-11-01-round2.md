# Bug hunt — 2026-11-01, rounds 2 to 6, and a test-quality audit

Read-only sweeps on `b9818f5d`, every finding re-read by hand before a change,
every fix watched failing first. The fixes are in the `CHANGELOG.md` entries
of 2026-11-01, 11-06, 11-07 and 11-16, one line each here. What this page is
still for: **what is open**, and § What we do not know, with what would settle
each point.

Trap for a mutation control: a restore and a rebuild inside the same second
leave Make with a stale object; sleep a second before rebuilding.

`clang --analyze` over the 270 first-party TUs: 53 warnings, no real defect; its
null-dereference at `JoystickInput.cpp:151` is a false positive (it loses
`d.rawCount` across a `std::array::fill`).

## Landed

| # | Defect | Pin |
|---|---|---|
| UI-1 | //c / //c+ Chat Mauve adapter could not be removed; `savedSlotCardKey` answers both sides | `slot_configuration_coordinator` |
| UI-2 | A //c PAL visit rewrote `hi_res_mode`; rule `Apple2Display::modeForProfileSwitch` leaves an RGB mode the user picked | `display_dirty_skip` |
| UI-3 | A refused Apply wrote `""` over absent slot keys; `Settings::capture`/`restore` | `settings_roundtrip` |
| UI-4 | `chatmauve_variant` persisted on a //c: the guard must ask for the LIVE profile | `frontend_device_panel_concurrency` |
| UI-5 | CCS 7710 and DAN ][ firmware toggles saved before the rebuild; `SettingRebuild.h` | `settings_roundtrip` |
| SES-1 | A session load destroyed a live Premium SoftCard //e (slot 0) instead of refusing | `session_machine` |
| SP-2 | SmartPort `CONTROL` on a bay with no unit answers `$28`, as the other calls do | `smartport_liron_parity`, `liron_smartport_dispatch` |
| DBG-3 | OS-calls panel's "Clear" moves `emitted_`, the signal the panel watches | `os_call_trace` |
| DBG-5 | Stack wrap in four trace decoders: the wrap belongs inside the 8-bit add | `os_call_trace` |
| MED-2 | `Dos33Disk::payload` on an empty vector | `dos33_disk_fs` (length clamp; the UB half is nightly-only) |
| TQ-H1 | `tools/check_ctest_skips.sh` matches every skip announcement shape, anchored | its self-test |
| TQ-D | `dos33_disk_fs` returns its 77 | — |
| TQ-C3 | `EzColorCard::takesMonitor() == false`, the Videoterm's `true` | the test that links each card |

## Verified, deferred

Closed since, all pinned or recorded in the CHANGELOG: CPU-1 (the host-pacing
law of 2026-11-30, DEV § Clock & threading), CPU-2, CPU-3, MED-1, MED-3,
MED-4, MED-5, NET-1 to NET-4, DBG-1, DBG-2, SP-1, SES-2 (`session_machine`:
the way out of a failed replacement is forward, a cold boot of the new
configuration), SES-3.

- **CPU-4 — both socket accelerators decode only `$C070`**: POM2 is right.
  [A] Zip Chip-8 and //c+ hardware tests reported in MAME PR #15387 (merged
  2026-05-27): "Zip only on C070". [B] The Zip Chip instruction manual (PDF
  pp. 14-15) names `$C070` alone. [D] MAME master `b2a182f0b7`
  (`apple2e.cpp:2042-2046`) follows the measurement; tag mame0287
  (`:2012-2025`) took the delay on all sixteen. The FASTChip's decode stays
  [F].
- **NET-4**: LISTEN outside SOCK_INIT is ignored; grade F, settled by a real
  card.
- **Open — DBG-4: the Debugger panel's snapshot holds `stateMutex` for 65 536
  `debugBank()` calls**, a full profile-map sort and up to 4 000 string copies
  every frame, including for collapsed sections. Only ~40 disassembly rows and
  the listed breakpoints ever read `snap.banks`. Not measured — the claim is
  from call counts, not a profile.

## Test quality, deferred

Closed: items 3, 4, 5 and 6 of the original list (`tests/TestTimeScale.h`;
`SKIP_RETURN_CODE` and `atomic_file_replace` on the portable leg;
`tools/check_ctest_inventory.sh`; the loose assertions, each with a mutation
control), and 2 (case E of `iic_external_smartport` uses `CardCat 1.94.po`).
`test_property_sweep` stays Linux/macOS. Left:

1. **Sub-case skips that exit 0.** The detector sees their shapes. Those gated
   on fixtures that ARE in `tools/test_media.sha256` should be fatal; the
   genuine host-capability gates (symlinks, hard links, `chmod` as root, a
   decimal-comma locale, Ghostscript, libslirp, Windows) want a
   `SKIP`-prefixed line plus an allow-list entry. Named worst:
   `diskii_lss_smoke` (7 of 11 cases on a missing `roms/diskii_p6.rom`, the
   two that pin the data-separator fixes included), `rom_import` and
   `pom2_core_api` (which fail instead of skipping), `card_snapshot_contract`
   (an empty blob disables 6 of 7 contract phases, and 9 firmware-carrying
   cards are dropped past the coverage guard).
2. **`POM2_MEDIA_WRITE_DEFAULT=protected` stops at ctest's edge**:
   `pom2_core_api_test` turns it off process-wide and mounts a hash-pinned WOZ
   from the test media. Nothing is dirtied, so nothing is written — one future
   edit away from a hash mismatch failing a *different* job.
3. **`tools/coverage_linked_sources.txt` against what CMake links.** A source
   linked since the last measured run and not recorded sits outside the drop
   guard; one `tools/coverage.sh --update` run settles how many.

### From the mutation audit of the last two hunts

42 fixes pinned, 8 weak, 8 unpinned. Unprotected, worst first:
`MediaSource`'s extension-less-URL archive unpacking and its soft-404 refusal (inside `download()`, which shells out to real curl —
they need the injection seam `RomFetchSources::download` has); `TMS9918`'s
`~regs[3]` UB fix, value-identical and therefore unpinnable by construction
(its guard is the nightly job); the held paste's hash hoist; the Machine-menu
Premium SoftCard tick; `mount35`'s lost `click` argument; the E-Z Color's
in-instruction bus-clock conversion.

## Could not verify

- A guest-built IPv6 frame naming `::1`: dropped by libslirp itself. [D]
  libslirp v4.9.3 `src/slirp.c:1290-1310` hands ETH_P_IPV6 to `ip6_input`, and
  `src/ip6_input.c:32-34` discards it while `in6_enabled` is false, which POM2
  sets (read from the qemu/libslirp GitHub mirror's tag).
- Whether any shipping guest probes a SmartPort chain with `CONTROL` code `$00`
  (SP-2's scenario): the field impact is inferred.
- Whether MSVC honours `-UNDEBUG` on the Windows portable leg. If it does not,
  the Windows cases assert nothing.

---

# Round 3 — seven fresh domains (same day)

Packaging/CI/release, CLI/headless/SDK, the browser build, printers, the
paint/sprite toolkit, the video cards, the card sound chips and cassette.

## Landed

| # | Defect | Pin |
|---|---|---|
| PKG-5 | `project(VERSION 1.1)`: CMake leaves a missing component EMPTY and `FILEVERSION 1,1,,0` is refused by `rc.exe`; normalised to 0 | — (`cmake -P` is the honest pin) |
| PKG-1 | The release gate runs `check_version_strings.sh` and the workflow-pin guard before the build | the guards |
| PKG-2 | `check_workflow_pins.sh`: any image must carry `@sha256:`. Trap: `grep -n` prints no filename for a single file, use `-H` | `--self-test` |
| WASM-1 | A printed page spawned a thread in the browser, where that aborts; encoded inline under `__EMSCRIPTEN__` | `key_chord_policy` (thread-spawn scan) |
| WASM-2 | The LaserWriter head looks for Ghostscript before it spawns, and is guarded at compile time | `key_chord_policy` |
| PRN-1 | ImageWriter II draft is 250 cps, not the correspondence tier's 180 | `imagewriter_smoke` |
| PRN-2 | Diablo 630 tab racks (`ESC -`, `ESC 1`) bounded at 32/16 and deduped: neither costs mechanism time, so a guest could freeze the UI | `imagewriter_escape` |
| VID-1 | HD6845S in interlace-and-video mode (R8 bits 1-0 = 11) has R9 + 2 rasters a row ([C] the UltraTerm firmware's own tables: R9 = 8 non-interlaced; R8 = 3 with R9 = 14, 11, 7, 11) | `videx_ultraterm` |
| SND-2 | `MockingboardCard` primes the SSI263's timed playback, as the Phasor does | — |
| SND-3 | `PhasorCard`'s speech scratch is reserved in `setSampleRate`: no allocation in the audio callback | — |

### SND-1 — fixed, but the reported symptom is NOT reproduced

The SSI263 playback stamps are slot-bus ticks (`busNow_`), the domain the
render cursor is paced in. The reported consequence — "speech goes mute under
any accelerator" — is unverified: a Sound II at 1×, 3.5× and 4× for ~0.4 s
measures the same energy (468.47), and reverting the stamp changes nothing.
The case is kept as a property test and labelled as such; a reproduction
belongs there.

## Verified, deferred — round 3

Closed on 2026-11-07, pins in the CHANGELOG: WASM-4 (screenshots and listings
are downloaded; the printouts history and the media cache stay in MEMFS),
WASM-5, WASM-6, PKG-3, PKG-4, CLI-1 to CLI-5 (no source-scan guard covers the
probes' output folder), VID-2, PAINT-1 to PAINT-4, PRN-3, PRN-4 (a real 630
would also end the page on `ESC L` / `ESC FF n` set at home; the "one line
must fit" floor is POM2's, because the blank sheets reach the durable history).

- **Open — WASM-3: the browser build compiles without exception handling**,
  but for the Disk Commander previews (`CMakeLists.txt`, `-fexceptions`).
  Every other `catch` in `src/` is dead there and a throw is an immediate
  `abort()`: a malformed numeric in a persisted `/persistent/state.cfg`
  reaching `std::stoi` would brick that origin on every later load. Latent: no
  live cross-type key exists. Enabling it everywhere costs bundle size and
  speed on the shipped demo, so it is the maintainer's decision (§ The WASM
  exception question, measured).

## Could not verify — round 3

- Whether MSVC honours `-UNDEBUG`; whether `actions/cache/save` on a reserved
  key warns or fails; the Windows `Compress-Archive` and macOS `.dmg` paths.
- The browser findings were read, not observed: no agent could run a real
  browser. WASM-1's chain (`ENOTSUP` → no landing pad → `abort()` →
  `Module.onAbort`) is inferred from the toolchain's own stub and the committed
  glue, both checked directly.
- Diablo 630 escape parameter counts (`ESC CR`, `ESC DC1`, `ESC SYN`, `ESC SUB`,
  `ESC SO`, `ESC EM`, `ESC CAN`, `ESC .`): settled since, each with its
  manual section in `ImageWriter_Diablo.cpp`. A handler that takes a parameter
  the command does not have eats the next byte of the document.
- `AppleParallelCard::slotRomRead`'s PROM address twiddle against MAME
  `a2pic.cpp:286-293`; the FX-80's default HT stop spacing; the Eve's and RVB
  Graph's register semantics beyond internal consistency; the Féline dot rules
  against fenarinarsa's captures.
- `Ssi263::renderSamples`'s DUR=1 advance averages 1.2 source samples where the
  frame ratio implies 4/3 — worth one line of AppleWin diff.
- Whether any shipping UltraTerm software writes `$C0n6` (VID-2's worst case;
  the card's own firmware, disassembled, only uses offsets 0-3), and whether any
  guest probes a SmartPort chain with `CONTROL` code `$00`.

---

# The WASM exception question, measured

Measured on the committed artifacts of 2026-11-01. `wasm/POM2.js` held zero
`invoke_*` thunks, zero `setThrew`, zero `__cxa_begin_catch`: emcc's default
(`DISABLE_EXCEPTION_CATCHING=1` plus `-fignore-exceptions`) strips every
landing pad. What remained was 414 bytes, fifteen libc++ type names in a
5 521 125-byte `POM2.wasm` (0.0075 %), which
`-sDISABLE_EXCEPTION_THROWING=1` would not remove (trap: count the exception
types only; a pattern catching every libc++ mangled name gives 21 KB). So
there is nothing to reclaim; the cost is that **a throw is an immediate
`abort()`**.

`key_chord_policy`'s source scan enforces the thread half: a
`pom2::guardedThread` / `std::thread` spawn reachable in the browser build
fails it. The property must be a compile-time `__EMSCRIPTEN__` guard, not an
early return at run time.

## Six more "cannot fail" tests, fixed

`iicplus_accelerator`, `iwm_mig_snapshot` and `mouse_card_applewin` return 77
when their dump is absent (a dump present but refused asserts);
`printer_glyph` asserts that CP437 row `$7F` is blank, with `$B0` as positive
control; `printer_grain_pileup` has a floor (`peak > 0.01`) beside its
ceilings; `key_chord_policy`'s scanner has two fixtures with a known answer
and asserts the number of lines it inspected.

---

# Round 4 — seven more domains, and the method changed what came back

Documentation drift, video post-processing, the slot bus, the pointing devices
and clocks, the Workstation Card + Z8530, the disk image format layer, and the
beam/video timebase. The method since: aim at the real silicon, fetch the
primary document rather than recalling it, re-check POM2's own `file:line`
citations, and report what is NOT known as a deliverable.

Primary sources actually fetched and quoted this round: MAME `apple2e.cpp`,
`a2bus.h/.cpp`, `a2ultraterm.cpp`, `a2videoterm.cpp`, `a2ssc.cpp`,
`a2thunderclock.cpp`, `grappler.cpp`, `ds1215.cpp`; OpenEmulator
`libemulation` `OEVector.cpp`, `OpenGLCanvas.cpp`, `AppleIIVideo.cpp`,
`CanvasInterface.h` and the *AppleColor Composite Monitor IIe* XML; AppleWin
`NTSC.cpp`, `MouseInterface.cpp`; the **WOZ 1, WOZ 2 and MOOF specs** and the
**2IMG spec**; the **Apple II Reference Manual (1979)** § EXPANSION ROM and
Table 33; **ProDOS 8 Technical Note #20**; the Csa2 FAQ R034 mouse
programming notes; cc65's `a2.stdmou.s`; applefritter threads on the PAL
crystal and clock.

## Landed

| # | Defect | Oracle | Pin |
|---|---|---|---|
| DOC-1, DOC-2 | README said the packages contain firmware; they contain none | `packaging/bundle.manifest` | `stage_data.sh --verify` |
| VID-1 | CRT scanlines half a row out of phase: the beam is brightest at the row CENTRE. Invisible at exactly 2× (`fwidth(outRow) == 1` zeroes `scanAA`) | OpenEmulator's glass shader: `sin(PI * textureSize.y * q.y)` squared is 1 at the row centre, i.e. `0.5 − 0.5·cos(π·outRow)` | needs a GL context (`crt_glass_resample` returns 77 without one) — recorded, not added |
| FMT-1 | A single-sided 400K WOZ 2 mounted as a scrambled 800K volume | WOZ 2 spec: INFO +1 Disk Type is "1 = 5.25, 2 = 3.5" only; sidedness is +37 Disk Sides | `woz35_load` |
| BUS-1 | "Lowest slot wins the DMA daisy chain" is POM2's convention, not MAME's (`set_dma_line` has no per-slot mask and no arbitration) | MAME `a2bus.cpp`; Apple II Reference Manual (1979) Table 33: pins 24/27 "usually connected" card-to-card | — (comment) |
| BUS-2 | `takesC800()` roster: the UltraTerm does claim the window | MAME `a2ultraterm.cpp:135`; the 1979 manual's § EXPANSION ROM | — (a roster test is the right pin) |
| INP-1 | On-screen //e keyboard's CONTROL latch uses `pom2::keychord::ctrlPunctCode` | IIe Tech Ref Table 2-3 | `key_chord_policy` (the table) |
| INP-2 | Paste paths report truncation against the free room; the cap itself is the DoS guard | — | — |
| DOC-3 | AppleWin's Tv sub-mode blends with the previous Apple scanline OF THIS FRAME, 3/4 + 1/4 | AppleWin `NTSC.cpp`, `updateFramebufferTVDoubleScanline` | — |

## Verified, deferred — round 4

Closed: the DS1216 12-hour mode (§ Round 5), the //c clamp holes (Mouse
Technical Note #7 confirms POM2's map, `MouseCoordinator.cpp`), the
"Apple IIe SuperDrive" offer (`superDriveFitsProfile`), the card IRQ lost on
Ctrl-Reset (CPU-2), the ESC/P, Diablo, `boot_sector_format`, FLUX and TMAP
findings, the demodulation controls greyed with "CRT effects" off (no test
reaches an ImGui panel), and the snapshot tails of `ClockCard` and
`IIcMouse`. Facts to keep:

- `SlotBus`'s active-card-cache staleness guard (`#ifndef NDEBUG`) runs in the
  tests, which add `-UNDEBUG`, and by design not in the shipped binaries.
- `~SlotBus` does not call `onUnplug()`: the CPU is destroyed first, so it
  would reach a freed `M6502` (`SlotBus.h`).
- A 3.5" track a capture lacks needs a zone-sized blank in
  `Sony35Drive::ensureCacheFor`: an empty cache makes `writeFlux` return
  silently (`disk35_flux_write`).
- The ProDOS block-device signature is **ProDOS 8 TN #20**, "Mirrored Devices
  and SmartPort", not the 1979 manual.

Open:

- **The Triad/Dot mask's vertical gap is not anti-aliased, and fades only with
  the horizontal `maskAA`** (`CrtEffectStack.cpp`), where every other
  high-frequency pattern in that shader fades on its own axis; **barrel and vignette
  are elliptical** where OE's are circular (OE divides the vertical axis by the
  display aspect) — the second changes the shipped look and wants a decision.
- **The OE demod kernel lives in several hand-typed copies**
  (`Apple2Display_OeDemod.cpp`, `NtscPostProcessor.cpp`'s GLSL, the
  transcription in `oe_demod_gpu_cpu_parity_test.cpp`); the GLSL one is
  checked only through that transcription, so a typo inside the shader string
  ships with the suite green.

## What we do not know — the round's real deliverable

### Measured, and the evidence favours POM2 over its own cited oracle

**The European PAL CPU clock.** Four candidates, and POM2's was the least
sourced while being the best founded. Recorded in `CpuClock.h` with the
numbers: POM2 1 015 625 Hz (the PAL line rate, 15 625 × 65, exact); MAME
1 016 966 Hz **under a `// FIXME: some of these values are probably wrong`
that sits directly above it** (verified on master — and its NTSC sibling there
is 1 021 800, not the 1 022 727 everyone uses, a second reason not to treat
that block as an oracle); crystal ÷ 14 = 1 017 889 Hz; and **~1 015 300 Hz
measured on a real PAL //e** ("1.0153 MHz on a good 12 digit counter using a
100 ms gating time", applefritter). Distances from the measurement: POM2
+0.032 %, MAME +0.164 %, crystal/14 +0.255 %. So POM2 is **5× closer** than
the figure it deferred to, and the measurement also says the PAL board does
*not* simply divide its crystal by 14. **Still unknown:** that is one hobbyist
reading of one machine, and no source for the PAL divider chain was found.
*Settled by:* a frequency counter on φ0 of two different European //e boards,
or the schematic. Until then, expect ~0.13 % drift when diffing a DIX capture
against `apple2eefr` — **and do not move the constant on the strength of that
diff.**

Since then `CpuClock.h` has a second measurement, [A] a logic-analyser capture
of a real PAL //e rev B: 1 015 650 Hz.

### Derived vs taste, in the video pipeline

**Derived, and now proven:** the 17-tap `lumaK` / `chromaSoft` kernels. The
agent fetched OE's `OEVector.cpp`, re-implemented
`chebyshev(17,50) → normalise → × lanczos(17,fc) → normalise` in Python at
fs = 4·315/88 MHz, and reproduced POM2's hard-coded coefficients **to all five
printed decimals**. The monitor XML confirms Y'UV at 2.0 MHz luma / 0.6 MHz
chroma, so a single chroma kernel for U and V is right. The YUV→RGB matrix is
verbatim OE. The NTSC master-clock figures are exact.

**Taste, and now written down as such:** `chromaSharp` (= 2 × luma, no hardware
analogue — and the lower half of that slider is a documented no-op while the
tooltip claims "more composite bleed"); `persistence = 0.4` (OE's Apple II XML
says persistence **0**); `phosphorGamma` (POM2-only, OE runs the glass in
gamma space with no curve); `scanlines`, mask strength, barrel, centre
lighting (OE's XML is 0.05/0.05/0.05/1/1, and POM2's barrel *number* is on a
different scale from OE's because the radius normalisation differs); the mask's
0.5/1.5 and `kMaskUnitsX = 1120` (a convention, where a real tube's pitch is a
millimetre figure); `rgbBandwidthMHz` for the Péritel cable (a brickwall where
the real cable is a 1st-order RC).

**And the AppleWin IIR path is tuned by its own authors with provenance
unknown** — `NTSC.cpp` itself carries *"Should this be 7.15909 MHz ?"* and
*"What filter is this ??"*. POM2 ports it faithfully; nobody knows what it
models. *Settled by:* a frequency sweep of the real filters, or the mkfilter
parameters AppleWin's author used.

**The biggest gap: PAL composite is a look, not a model.** POM2 generates the
signal at 4·fsc(NTSC) = 14.31818 MHz *always* and demodulates at fs/4, then
flips the V tap on odd lines. That flip *is* verbatim OE, but it is only
meaningful on a 4×fsc grid — and PAL fsc is 4.43361875 MHz, so fsc/fs ≈ 0.311,
not 0.25. European machines' composite colour was genuinely marginal for this
reason. *Settled by:* a composite capture of a French //e or //c into a
Péritel-era monitor, plus the PAL encoder schematic.

### Silicon vs contract, in the disk formats

**The real magnetic surface:** WOZ 1/2 (5.25") keeps all 160 quarter-track
slots, scales cells by `optimal_bit_timing`, models weak bits on MAME's
amplifier rule deterministically in (revolution, zone, interval), and **fully
honours the WOZ 2.1 FLUX chunk** — 125 ns tick positions per quarter-track,
read, spliced on write, and re-emitted as a delta stream including growing the
TRKS allocation. MOOF / WOZ 2 (3.5") likewise keeps cells at 125 ns.

**An idealisation, and here is the cost.** `.dsk` / `.do` / `.po` / `.d13` /
2IMG-sector images are **synthesised** from sectors at mount — a fixed 14-byte
sync gap, `D5 AA 96`, `D5 AA AD`, `DE AA EB`, 6112 of 6656 nibbles. Nothing of
the original surface survives, so these containers cannot represent *at all*:
non-standard prologues/epilogues, altered volume/track/sector/checksum bytes,
nibble-count timing (spiral/track-arc), half- and quarter-tracks, weak or
unformatted-sector checks, synchronised tracks, mixed 13/16-sector disks, or
any sector count but 13 and 16. **And the reconstruction's one constant is
fitted to POM2's own encoder, not to hardware**: `kSyncMinRun = 5` decides
which `$FF` run is self-sync, so it is wrong in both directions by
construction. *Settled by:* an Applesauce flux capture of a disk written by
real DOS 3.3 RWTS and one by real ProDOS, re-deriving the threshold instead of
fitting it.

Also written down: the 3.5" GCR is decoded to blocks **at load**, and the 12
tag bytes of every 524-byte sector are decoded and **discarded**, so a
MOOF→`.po` export loses them irrecoverably (unknown whether any Apple II-side
software reads them); 1.44 MB MFM is sector-level and cannot be formatted from
inside the emulator; `.nib`/CNib2 infer sync position and CNib2 has a
272-nibble per-track write black hole POM2 refuses rather than loses.

**Does POM2's write path produce flux a real Disk II would read back?** The
repo's claim is narrower than yes, and the honest answer is now recorded: the
whole 5.25" timeline runs **~2.2 % fast**, deliberately —
`lssCyclesPerCell()` is an integer, so a 4 µs cell is laid at 8 LSS cycles
where MAME's 2 043 600 Hz makes it 8.17; a revolution is 195.6 ms instead of
200. Any protection measuring absolute rotational time rather than relative
byte counts reads ~2 % off. And POM2 **ignores the WRIT chunk entirely** while
mutating BITS — WRIT is exactly the chunk that tells an imager how to lay a
track on physical media, including the BITS checksum that says whether BITS
changed since WRIT was made. *Settled by:* writing a POM2-modified WOZ back to
a floppy with an Applesauce and booting it on real hardware.

### Silicon vs contract, in the input devices

`MouseCard` + `M68705P3` + `MC6821` is the card: the real mask ROM executed at
510 900 machine cycles/s. `IIcMouse` is the IOU circuit at the latch/edge
level, with one deliberate divergence (back-pressure, because a host pointer
moves faster than any physical mouse and MAME's unconditional emission loses
edges). `ClockCard` and `NoSlotClock` are bit-level.

`MouseCardAppleWin` is an HLE **of the 68705's firmware**, not of the 68705,
and what that cannot reproduce is now written down: the timing of a
command/reply (POM2 answers in zero emulated time, so firmware that races the
handshake sees the wrong answer); the undocumented commands and MCU RAM (`$F0`
answers the eight clamp bytes and **0 for every other MCU address**);
quadrature at all (no X0/X1/Y0/Y1, no sub-unit motion, no direction-bit phase);
the VBL phase, which POM2 *reconstructs* from the cycle counter and, on a //c,
**patches three ROM bytes** to skip INITMOUSE's `$C019` calibration loop
entirely; the clamp-window edge case where `setClampX/Y` clamps the live
position though Csa2 R034 says the real //c and AppleMouse card do not; and the
PIA-side interrupts, wired in MAME and dead here. `MouseSync`'s absolute closed
loop is not hardware at all.

### Documents nobody verifying this code has read

Since read: Apple II Mouse Technical Notes #2 (`MouseCardAppleWin.cpp`: the
default 60 Hz rate, TIMEDATA taken at the next INIT), #3 (*"The mouse position
retains the last values it had before the mouse was turned off"*, in the
tracked `docs/Apple 2 Tech Notes 1993 03.pdf`) and #7 (`MouseCoordinator.cpp`:
the //c clamp map), the uPD1990AC and DS1216E data sheets
(§ Round 5), Sather (§ Round 6), the Apple IIe Technical Reference Table 2-3
(`KeyChord.h`).

### Bus questions the documents cannot settle

Whether **/RESET clears a card's own `$C800` enable flip-flop** is *per-card*:
the 1979 manual's Figure 9 shows the `$CFxx` decode driving the flip-flop's
reset input, not bus pin 31, so a 74LS74 with /RESET unconnected keeps it
(POM2's model, which matches MAME exactly) and one with it wired drops it.
Whether the window is claimed by /IOSEL or /DEVSEL is **self-contradictory in
the primary source**: § EXPANSION ROM says the flip-flop "should be turned on
by the DEVICE SELECT signal (the one which enables the 256-byte PROM)" — but
Table 33 defines DEVICE SELECT as pin 41 (`$C0nX`) while the signal that
enables the PROM is I/O SELECT, pin 1 (`$CnXX`). And two cards both touched is
electrically indeterminate on real hardware; MAME's own comment calls
first-one-wins a modelling choice, which POM2 copies and says so.

---

# Round 5 — the three documents the method said to go and get

Round 4 closed with a list of documents "nobody verifying this code has read".
Three of them were hunted down the same day, with `scrapling` walking directory
indexes rather than guessing file URLs. All three are on **bitsavers** (mirror
`ftp.mirrorservice.org/sites/www.bitsavers.org`), none of them where a search
engine points:

| Document | Where it actually is | Pages that matter |
|---|---|---|
| **Diablo 630 / 630ECS API Interface Manual**, 90440-00A Rev A (12/82) | `pdf/diablo/printer/630/` | § 3.5 command summary (3-12/3-13), § 3.9.4, § 3.13, § 3.24 |
| **Diablo 630 / 630ECS Maintenance Manual**, 90443-02A (3/83) | same directory | reference, not yet mined |
| **DS1216E SmartWatch ROM 64/256K** data sheet | inside `components/dallasSemiconductor/_dataBooks/1992_Dallas_Semiconductor_Product_Data_Book.pdf` | **pp. 5-22..5-25** |
| **uPD1990AC Serial I/O Calendar & Clock CMOS LSI** data sheet | inside `components/nec/_dataBooks/1983_NEC_Integrated_Circuits_for_Consumer_Use.pdf` | **pp. 792-805** (+ app. note p. 1106) |

Three dead ends worth recording so the next search skips them: Dallas lives
under `components/dallasSemiconductor/`, **not** `components/dallas/`, and has
no per-part datasheet directory at all — only the three data books. NEC's
`components/nec/_dataSheets/` has twenty-odd parts and **not** the 1990A; the
clock/calendar LSIs are filed as *consumer* ICs, so neither the Microcomputer
Catalogs (1982, 1984) nor the Intelligent Peripheral Devices book contain it.
And analog.com / maximintegrated.com no longer serve the DS1216 datasheet at
any of the four obvious URL shapes (404/522); the data book is the way in.

## Landed — round 5

| What | Source ([B] Diablo 630 manual unless said) | Pin |
|---|---|---|
| `ESC S` returns control of HMI to the SPACING switch | § 3.9.4.1 | `imagewriter_escape` → `testDiabloEscSandX` |
| `ESC X` cancels Auto Underscore, Bold Overprint, Shadow Print, Program Mode, Offset Selection, Auto Justify, Auto Center; *"Increased carriage settling time and proportional space mode are **not** cancelled by ESC X"* | § 3.24.11 | same |
| Remote reset: `ESC SUB I` (immediate) and `ESC CR P` (queued) return to power-up conditions; POM2's input stream is the queue, so both call `resetPrinter()`. `ESC SUB` `R`, `SO`, `1`, `3` are left alone: no error conditions, a memory test, and status bytes this head has no return path for | § 3.23.1, § 3.9.4 | `testDiabloRemoteReset` |
| DS1216E hours register: bit 7 high = 12-hour mode, then bit 5 = PM; 12 AM is midnight, 12 PM noon | [B] DS1216E § AM-PM/12-24 MODE | `no_slot_clock_smoke` → `testTwelveHourMode` |

Trap for the HMI test: 12/120" = 0.1" is this head's own 10 cpi cell, so a
test at that HMI passes with `ESC S` neutered.

## Confirmed, not changed — round 5

The documents also settled a pile of things POM2 had right on someone else's
authority. Recorded because "verified against the silicon's own data sheet" is
a different claim from "matches AppleWin":

**DS1216E.** The 64-bit comparison pattern is `C5 3A A3 5C C5 3A A3 5C` sent
*"LSB to MSB"* (Figure 1, p. 5-24 — and the **prose NOTE under that figure
drops a byte**, listing only seven; the bit table is the authority, which is
now said in `NoSlotClock.h` so nobody "fixes" the constant from the sentence).
A2 low = write with data on A0, A2 high = read on DQ0. *"Prior to executing the
first of 64 write cycles, a read cycle should be executed"* — the pointer
reset POM2 does. *"If a match is not found, the pointer does not advance and
all subsequent write cycles are ignored"* — the sticky disable. *"If a read
cycle occurs at any time during pattern recognition, the present sequence is
aborted and the comparison register pointer is reset"* — the way out, which
round 4 had down as "AppleWin's word". The eight registers are 0.01 s /
seconds / minutes / hour / day / date / month / year, BCD, stepped *"starting
with bit 0 of register 0 and ending with bit 7 of register 7"*. All as POM2
had them.

**uPD1990AC.** *"Binary Coded Decimal (except 'Month' which is Hexa-Decimal
Code)"* — POM2's month-as-4-bit-binary in the high nibble, which round 4 had
flagged as resting on a POM2-internal inference from the ThunderClock's own
firmware, is NEC's own specification. Fig. 1 is the register map and says
**"40 Bit Shift Register"** in so many words, with output *"from LSB of
Second"*; two comment lines in `ClockCard.cpp` said 48 and are corrected (the
code always used 40). The command table on p. 796 matches POM2's mode decode
and MAME's enum exactly — `000` Register Hold / DATA OUT = 1 Hz / TEST
released, `001` Shift / DATA OUT = LSB, `010` Time Set & Counter Hold / LSB,
`011` Time Read / **0.5 Hz**, `100`/`101`/`110` TP = 64 / 256 / 2048 Hz each
releasing TEST, `111` TEST — and it states the group rule POM2 models:
*"Groups '0' and '1' hold their functions independently"*, so a group-0 command
cannot move the TP rate. There is no 4096 Hz mode, confirming POM2's note that
`MODE_TP_4096HZ` is uPD4990A-only.

**Diablo 630.** Every parameter count POM2 had guessed is in § 3.5 and § 3.9.4:
HMI = (n − 1) × 1/120" via `ESC US`, VMI = (n − 1) × 1/48" via `ESC RS` (so
round 2's swap fix was right, now on the primary source rather than on a
recollection of it); `ESC FF n` sets lines per page to **n itself**, 1..126;
`ESC HT n` → *"Horizontal Position = (ASCII character − 1) × HMI"*, leftmost
position = 1; `ESC VT n` → *"Vertical Position = (ASCII character − 1) × VMI"*,
top line = 1; `ESC L` and `ESC T` take **no** parameter. A comment block in
`ImageWriter.cpp` claiming `ESC FF n` and `ESC L` were left undecoded *because*
their parameter counts were uncertain was doubly wrong — the counts are
documented and the code decoded both anyway — and is replaced by the citations.
`ESC O` for bold and `ESC &` to clear it are § 3.24.4's (the summary table's
"ESC a" and "ESC de" are OCR damage; the prose section is clean).

## What we still do not know — round 5

**The DS1216E's day-register control bits, deliberately not modelled.** Bits 4
and 5 of the day register are the RESET-pin enable and the oscillator control
— *"when set to logic 1, the oscillator is turned off"* — and the data sheet
says both **ship as 1**. POM2 reads them back as 0, which is the state of a
running clock whose RESET pin is live, and ignores them on a write, so a guest
cannot stop POM2's clock the way it could stop the chip's. Honouring the
oscillator bit would mean any driver that writes the day register with bit 5
set freezes the user's clock, and no Apple II NSC driver POM2 has read does
that deliberately. *Settled by:* a disassembly of one shipped `NS.CLOCK`
set-time driver showing what it puts in register 4.

**Whether any Apple II SmartWatch utility uses the DS1216E's 12-hour mode:**
unverified.

**The uPD1990AC's power-on TP rate.** NEC documents no default for group 1;
POM2 takes MAME's. *Settled by:* a scope on TP of a cold ThunderClock+ before
the firmware's first `STB`.

**The uPD1990AC's leap year, where POM2 is deliberately better than the
chip.** *"The correction for length of the month is automatically performed and
leap year is not automatically performed. But it is possible to set calendar
FEB. 29, and the day after, it will be Mar. 1."* POM2 synthesises the nibbles
from the host clock on every read, so its calendar is Gregorian: a real
ThunderClock+ left running across 29 February in a non-leap year rolls to
1 March and POM2 does not. Modelling that would mean carrying the chip's own
counter instead of the host's, which is the one thing that makes POM2's clock
survive a rewind. Stated in `ClockCard.cpp` so it is not mistaken for fidelity.

**Diablo `ESC W` (shadow print) and `ESC % / ESC N` (carriage settling
time).** § 3.24.5 and § 3.24.6 describe both precisely — shadow is a second
strike 1/120" over, settling time goes to 20 ms — and POM2 models neither,
because its page model has no shadow bit and no settling time to spend.
Dropped with their `ESC`, which is what the LaserWriter's subset did with
commands it did not carry, and now said out loud instead of hidden in "only
the unambiguous commands are decoded".

# Round 6 — Sather, read at last

Round 4 listed *"Sather in full text"* among the documents nobody verifying
this code had read: the scan found then was a 136 MB image PDF with no text
layer, and only two pages were rendered, for the `$18` HBL offset. Round 6
went back with `tesseract` available and found the better copy:
**archive.org item `utaii`** carries *Understanding the Apple II* (Jim Sather,
Quality Software, 1983) as a 35 MB PDF **and a 1 MB `_djvu.txt` OCR layer** —
searchable, and the figures rendered from the PDF when OCR mangles a table.

**And the IIe book too, on the owner's instruction** (the 1985 original has
been out of print for forty years; A.P.P.L.E.'s 2024 remaster is a different
edition). archive.org item **`Understanding_the_Apple_IIe`** is open and
carries a 1.46 MB OCR layer *and* a 29 MB searchable `_text.pdf`; the Asimov
mirror has the scan too. Sather never wrote a **IIc** book — the //c oracle is
Apple's own *Apple IIc Technical Reference*, fetched as archive.org
`AppleIIcTechnicalReference2ndEd`.

**A method note the owner supplied mid-round, and it changed an outcome.**
This book's OCR is visibly noisy — "lOU" for "IOU", "ail" for "all",
"occur.s." — and a behaviour change was about to rest on one OCR'd sentence.
The page was rendered and read instead. The sentence survived verbatim, but
the page number did not (7-3, not the 7-6 inferred from the text offset), and
the rendered page carried Sather's own hedge, which the OCR run had buried.

## Landed — round 6

**The floating bus had no address pin at all, and now has a printed one.**
`Memory::floatingBus` is a verbatim port of MAME's `apple2video.cpp`
`scanner_address` — a port of a port — and the only test on it
(`floatingbus_page2_smoke`) checked the PAGE2 / 80STORE gating, not a single
address. Yet the addresses are the whole point: every vapor lock and every
floating-bus RNG depends on them.

Sather prints the answer twice. **Figure 5.6, p. 5-11** is the TEXT/LORES
scanning map — HBL base and display base for all 32 character rows, pages 1
and 2, in hex *and* decimal. **Figure 5.9, p. 5-45** is the HIRES map, per
scanline. POM2 reproduces **every value in both** (64 + 128 checked), plus the
five rules p. 5-11 states above its table and the figure's footnote:

| | Sather | POM2 |
|---|---|---|
| 1 | HBL is A12 in TEXT/LORES, so HBL and HBL' memory are disjoint — *"this is not true in HIRES mode"* | ✅ and Figure 5.9 shows the HIRES overlap: HBL base `$2068`, display base `$2000`, same page |
| 2 | HBL memory begins **`$18` before** display memory **plus `$1000`**, 128-byte wraparound | ✅ (the `& 0x0F` on the offset sum *is* the wraparound) |
| 3 | *"The first address of HBL is always addressed twice consecutively, because H0-H5 is in the all zero state for two consecutive scans"* | ✅ `h_clock - (h_clock > 0)` — and the table's own column header draws it: `00123456789ABCDEF01234567` |
| 4 | In VBL the offset sum is H5-H4-H3 **minus 0100**, against H4-H3-H2 **minus 0011** at screen top: *"$400 minus $8 gives $478; not $3F8"* | ✅ exactly, from `addend2` going to `0b1111` when V3 and V4 are both set |
| 5 | Wraps at the 128-byte boundary: before `$400` is `$47F` in VBL, **`$147F`** outside | ✅ both |
| footnote | 32 rows a frame, each scanned 8 times except the last, scanned **14** (24×8 + 7×8 + 14 = 262) | ✅ |

Pinned `video_scanner_sather` — which recovers the scanner's address by
walking a marker through RAM rather than reimplementing the formula it is
checking — with four mutation controls (the `0x0D` offset constant, the HBL
A12 bit, the two-zero-states rule, and the HIRES `v_A` bit; each kills it).

## An erratum in the primary source

Rule 2's printed Applesoft sequence ends `30 HBL = HBL+1024`. It must be
**+4096**. The prose one line above says "plus `$1000`", and Sather's own
table settles it against his program: row 0 has BASE `$400` and HBL `$1468`;
`$400 - 24` wrapped by step 20 is `$468`, and `$468 + 1024` is `$868` — text
page 2, which is not what the table prints, while `$468 + 4096` is `$1468`,
which is. POM2 and MAME set A12 and are right. Recorded in the test, in
`Memory.cpp` and in DEV so nobody "corrects" the code toward the program.

## Confirmed, not changed — round 6

**The long cycle, which POM2 had derived for itself.** `CpuClock.h`'s
912-periods-per-line argument — the one the PAL clock rests on — was POM2's
own reasoning. It is now Sather's, in two independent places. Ch. 3: *"The
normal 6502 machine cycle lasts 14 PERIODS or about .978 microseconds. The
long cycle lasts 16 PERIODS or about 1.12 microseconds. There are three
frequencies involved here: the primary frequency at which the 6502 is operated
for 64 out of 65 cycles, 1.0227 MHz; the secondary frequency at which the 6502
operates for 1 out of 65 cycles, .8949 MHz; and the composite frequency which
actually is the number of machine cycles per second, **1.0205 MHz**."* And
ch. 8 from the other side: *"560 out of 912 14M periods are displayed in a
horizontal cycle (remember the long cycle)"*.

**And why POM2 does not need to model the stretch.** Ch. 3 gives the long
cycle its purpose: there are 3.5 COLOR REFERENCE cycles in a scanner cycle, so
the burst phase alternates 180° every cycle — *"a seven dot HIRES pattern
represents different colors when it is stored in an even RAM address than when
it is stored in an odd RAM address"* — and with 65 cycles to a line, an odd
number, the START phase would alternate every line too. *"By delaying video
shift timing half a color reference period once every horizontal line, the
same beginning phase relationship occurs every horizontal line."* POM2's
renderer restarts each line at the same phase, which **is** that effect; and a
6502 counting cycles sees 65 either way, the long cycle being one cycle, just a
longer one.

**The paddle 558's no-retrigger rule**, which POM2 models on MAME's authority,
is Sather's too: *"the timer pulse may still be high from the previous PREAD
routine which read Timer 0, and the timers are not retriggered by C07X if they
have not yet reset from the previous trigger."* He also notes the 558's RESET
input *"is not utilized in the Apple"* and that all four triggers hang off the
single `$C07X` line — which is why POM2 re-arms all four axes, not the
addressed one.

## Acted on, and what is still open — round 6

**POM2's NTSC and PAL clock constants are not the same KIND of number, and
now both are sourced.** NTSC ships 1 022 727 (= 14.31818/14, Sather's
*primary*, the frequency for 64 of every 65 cycles); PAL ships 1 015 625, the
long-cycle **average**. Sather's composite — *"which actually is the number of
machine cycles per second"* — is 1.0205 MHz, i.e. 1 020 484 Hz. So POM2's NTSC
cycles→seconds conversions (audio queues, SSI263 phoneme lengths, the
cassette) run **0.22 % fast** against hardware where its PAL ones do not, and
its NTSC wall clock is 60 Hz where the machine is 59.92. **Not changed**: the
error is inaudible, the constant is in `CLAUDE.md` and pinned by a dozen tests,
and the emulated BEAM is unaffected — `advanceCyclesVideo` and `floatingBus`
take the scanline from 65 × 262 = 17 030 cycles, not from this constant.
*Settled by:* deciding whether POM2 wants the primary or the composite
frequency, and making both standards agree.

**The display was the wrong shape in all three modes, so there is now a
fourth** *(added on the owner's instruction)*. § ASPECT RATIO IN THE APPLE
DISPLAY: NTSC displays 53.6 µs of a 63.6 µs line (84.3 %) and 242.5 of 262.5
lines (92.4 %), so a 4:3 raster gives HD/VD = 1.46; the Apple displays 560 of
912 periods (61.4 %) and 192 of 262 lines (73.3 %), so *"the display window is
**1.225** times as wide as it is high"* and its pixels are ~0.84 as wide as
tall. `Crt43` over-stretches by ~8.8 %, `Square` by ~19 %.

`AspectMode::Measured` joins them — View ▸ Display ▸ Aspect ratio, the command
palette, and `aspect_mode=measured` in `state.cfg`. **Not** the default: 4:3 is
what every other emulator and every comparison screenshot uses, so the shape
stays an explicit choice. It follows the **video standard** rather than being a
constant, and the menu label carries the live number, because the same
derivation on PAL gives **~1.507** — a PAL Apple puts 192 lines in a 312-line
field, so its window is *wider* than square pixels where an NTSC one is much
narrower. That is why European machines showed those deep top and bottom
borders. **The PAL figure is POM2's own application of Sather's method, not
his** — he wrote about an NTSC machine — and `measuredWindowAspect` states the
PAL raster numbers it used (52 µs of 64, ~287.5 of 312.5 lines) so the
derivation can be checked. *Settled by:* a ruler on a Péritel-era monitor
showing a known-square test pattern.

**The paddle pulse had no floor, which Sather's formula gives it** *(fixed on
the owner's instruction)*. `(RP + 100) × .022` µs: the `+ 100` is a series
term, so the network emits a ~2.2 µs pulse **even with the pot at its stop**.
POM2 and MAME (`apple2e.cpp:1007`, 10 800 ns a count, no offset) both dropped
it, so a paddle at 0 produced a zero-length pulse. PREAD cannot tell — its
first sample is 10 cycles after the strobe — which is why it went unnoticed,
and which is also what makes the fix safe. `pulseCycles()` is now
`value * 11 + 2`, pinned by `input_io_smoke` → `testPaddlePulseFloor`, with
mutation controls at 0 and at 12 (the latter would push PDL(n) off by one).

**What was NOT done, and why, because it is the more obvious reading of the
same formula.** A 150 kΩ pot sweeps to **3300 µs**, i.e. 3300/10.8 ≈ **306**
PREAD counts, where POM2's axis tops out at 255. Mapping the 0..255 host axis
onto the full electrical sweep would reproduce the hardware exactly — and
would put the stick **centre at 154 counts instead of 128** and leave the top
~17 % of travel all reading 255, because PREAD saturates (`INY` wraps, `BNE`
falls through, `DEY` leaves $FF). That is faithful to an *unadjusted* paddle.
Apple's own setup instructions, every game, and MAME all assume a controller
trimmed so full travel is 0..255, so POM2's axis stays the adjusted-controller
count — now said in `PaddleInputs.h` with the 306 written down as a constant
rather than left as a claim in a comment.

## Two more findings, from the IIe book (fetched later in the round)

**The //e's missing HBL phantom row was MAME's word; now it is Sather's,
twice over.** p. **5-10**, § TEXT/LORES Scanning: *"In TEXT/LORES, A15, A14,
A13, and A12 equivalents are false (low, ground, zip). The A10 equivalent is
(80STORE' . PAGE2)', and the A11 equivalent is 80STORE' . PAGE2."* No A12
term — and that A10/A11 pair is exactly POM2's `Page2 = page2 && !80store`
base select, which the table at the foot of the same page spells out.

The second confirmation is the better one: **the two editions differ exactly
as the hardware does.** The 1983 book's rule 1 is *"HBL scanned memory begins
$18 bytes before display scanned memory **plus $1000**"* with a THREE-step
Applesoft sequence; the 1985 //e book's is *"HBL scanned memory begins $18
bytes before display scanned memory"* with a **two**-step one — `30 HBL =
HBL+1024` is simply absent, because a //e has no A12 image to add. Not a
defect in POM2, but the test could stop refusing to assert it, and does.

**A bonus from that page: the canonical vapor lock, in Sather's own code.**
*"If you zero out all scanned memory except for the bytes in the blanking
period preceding a given horizontal display line, you can detect the beginning
of that horizontal scan with the following loop"* — `PAGE1 EQU $C054` /
`WAIT LDA PAGE1` / `BPL WAIT`. That is the shape `vapor_lock` and DROL's
`LDA $C050 / CMP #$80` both take, and it is the primary-source justification
for DEV § Soft switches' rule that an undriven `$C0xx` read must return the
scanner byte.

**A second, minor erratum, caught by having both editions.** The 1983 book's
rule 4 reads *"H5-H4-H3 minus 0100. This is almost the same as the top of the
displayed screen (**H4-H3-H2** minus 0011)"*; the //e book's same sentence
reads **H5-H4-H3** in both halves. The //e wording is the self-consistent one
and the one that matches the code (`addend1 = (h_5<<2)|(h_4<<1)|h_3`), so the
1983 `H4-H3-H2` is a typo. Recorded, not acted on — POM2 already agrees with
the arithmetic either way.

**A //e RESET clears the DHGR (AN3) latch, and POM2 kept it.** This one *is* a
defect, and the citation was the giveaway: `resetSoftSwitches(warm)` preserved
`display.dhgr` citing MAME `apple2e.cpp:1459-1471` **and** Sather Fig. 7.1,
and both say the opposite. Sather p. 7-3, note 1 to Figure 7.1 — read off a
**render** of the page, per the owner's warning about this book's OCR:
*"All soft switches except KEYSTROBE, TEXT, and MIXED are reset when the
RESET' line drops low. All soft switches appear to be cleared at power up."*
Three names; AN3, one of the IOU's four annunciator soft switches and what
drives DHGR on a //e, is not among them. MAME agrees with its own citation —
`reset_w` carries the comment *"Certain IOU switches off (80STORE, 80COL,
ALTCHR, PAGE2, HIRES, AN0, AN1, AN2, AN3) // Sather, Fig 7.1"* and then does
`m_an0 = m_an1 = m_an2 = m_an3 = false;`. So Ctrl-Reset out of a double-hi-res
program left POM2 in DHGR where the hardware drops to plain HGR, shredding the
first frame after the reset. Fixed, pinned by `video_scanner_sather` →
`testIIeResetClearsDhgr` (which also asserts TEXT and MIXED still survive, so
the fix is not a blanket wipe), mutation-controlled.

**Checked and correct: `$C019` polarity on a //e, and the frame length.**
p. 3-23, § SWITCHING SCREEN MODES IN TIMED LOOPS, rendered because the OCR
scrambled its two listings into contradicting each other: `VBLOFF EQU $C019
MINUS => VBL', PLUS => VBL`. Bit 7 SET means VBL' — *not* blanking, i.e. the
beam is in the displayed region — which is POM2's `nowActive ? 0x80 : 0`.
(The //c path correctly differs: there `$C019` is the latched VBLINT flag per
Apple IIc Tech Note #9, not the live beam.) The same paragraph states the two
figures POM2's video geometry uses: *"A horizontal scan in the Apple takes
exactly 65 machine cycles of the 6502. A vertical scan takes exactly **17030**
machine cycles"* — not the 17045 the worker budgets per UI tick, which is the
split `CpuClock.h` already documents. It also hands over the canonical
beam-raced split-screen idiom (poll `$C019`, then count 65 cycles a line),
which is what POM2's `vbl_edge_phase` and MAD EFFECT work against.

**The bound on that claim, from the same page:** Figure 7.1 is *"only a
functional representation resulting primarily from my investigations of Apple
IIe operational features. Hopefully Figure 7.1 is functionally correct, but it
does not correctly depict such circuit details as true arrangement of logic
gates and flip-flops."* It is a very good functional model and it agrees with
MAME; it is not a die shot. *Settled by:* a scope on AN3 across a Ctrl-Reset.

**Two other POM2 citations into these books were checked while here and are
correct**: `DEV.md`'s *"Sather Fig 5.13"* for the language-card reset state
(5.13a is the MMU functional diagram, showing reset detection and the soft
switches, and the numbered note beside it reads *"When a system reset occurs,
all MMU soft switches are reset (turned off). High RAM is disabled for reading
and enabled for writing. PRE-WRITE is reset, and bank 2 is selected"* —
exactly POM2's `lcBank2Active=true`, `lcPrewrite=false`), and `CpuClock.h`'s
`$18` HBL offset, cited to *Understanding the Apple IIe* **p. 5-10**, which
the rendered page confirms is the right page.

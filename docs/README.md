# POM2 documentation

The index of every document except the implementation pages, which
[DEV.md](../DEV.md) indexes. Each line says which question the page answers:
open only the one you need, and search the long ones.

The reference pages describe the current source checkout, including untagged
changes. Downloaded packages follow their own release notes. Dates on audits,
measurements and plans identify the evidence they record; they do not assert
that the current candidate has repeated those runs.

## Using POM2

- [User guide](USER-GUIDE.md): how do I install, configure and use it? Long; jump to
  [the workspace](USER-GUIDE.md#arrange-the-workspace), [images and drives](USER-GUIDE.md#pick-the-right-image-and-drive),
  [browser disk import](USER-GUIDE.md#browser-disk-import) or [screenshots and settings](USER-GUIDE.md#screenshots-and-settings).
- [Machine reference](machine-reference.md): what are the memory map, profiles, default slots, resets, keys and CLI rules?
- [Sessions](session-format.md): what does a `.pom2session` hold, why is one refused, and what is its wire format?
- [Debugger guide](debugger-banks.md): how do I stop in one bank, set conditions, assemble, load symbols, profile or go backwards?
- [Printer detection](printer-detection.md): what can a guest program read to find a printer, and how do the CLI and HTTP control it?
- [Libretro core](../libretro/README.md): how do I build the RetroArch core and install its firmware?

## Changing the code

- [Conventions](conventions.md): what is the full text of each project rule, with its reason, exceptions and tests? ([in short](../CLAUDE.md))
- [Subsystem map](subsystem-map.md): which files own a subsystem, and where is it explained?
- [Developer reference](../DEV.md): how is a subsystem implemented, and what are its traps? It is the index of `docs/dev/`,
  the AI control server's HTTP routes included.
- [Performance](PERFORMANCE.md): what was optimised, what did it buy, and how do I measure a change to the hot path?
- [SDK](SDK.md): how do I embed the core through the C++ facade? Example: [CMake consumer](../examples/pom2_core_consumer/CMakeLists.txt),
  [host program](../examples/pom2_core_consumer/main.cpp). The application's sessions and debugger are separate from that facade.
- [Portable tools](backlog/pom1-tools.md): how do I build the ten tools as libraries, without the emulator (for POM1)?
- [Distribution](distribution.md): what is pinned, what may the repository hold, how is a version bumped, what does a package carry?
- [Contributing](../CONTRIBUTING.md), [security policy](../SECURITY.md), [third-party notices](../THIRD-PARTY.md).

## How faithful is it?

- [Parity dashboard](audits/emulation-parity.md): how closely does each subsystem follow its reference, and what are its known gaps? Each row keeps its audit date.
- [LLE/HLE matrix](lle_vs_hle.md): does a subsystem emulate the silicon or only its contract, and why?
- [Graphics comparison](graphics_modes_comparison.md): what does each hi-res render mode compute, from which source, and how does it look?
- [Software corpus](test_corpus.md): which real programs stress which corner, in what configuration, with what result?
- [Sirius Joyport](hardware/sirius-joyport.md): what does the Atari side emulate, on what evidence, and what is unverified?

## Work and decisions

[TODO](../TODO.md) is the action queue. A historical bug report in a backlog
requires current verification before being treated as an open defect.

- [Scope decisions](decisions/project-scope.md): is this core, supported, frozen or deliberately excluded?
- [Backlog rules](backlog/README.md): how does a task move, and what must not be scheduled again?
- What is open, and when is it done, in
  [CPU and memory](backlog/cpu-memory.md), [display](backlog/display.md), [audio](backlog/audio.md),
  [storage](backlog/storage.md), [slot cards](backlog/cards.md), [cassette](backlog/cassette.md),
  [network and FujiNet](backlog/network.md), [input](backlog/input.md), [UI and debugger](backlog/ui-debugger.md),
  [WebAssembly](backlog/wasm.md), [architecture and tooling](backlog/architecture-tooling.md), [validation](backlog/validation.md)?
- [Releases](backlog/release.md): which gates must a release pass, and which remain?
- [Parked projects](backlog/parked.md): which MAME cards are worth porting, and where does the bare-metal Raspberry Pi edition stand?
- [Possibilities](backlog/possibilities.md): which ideas are not tasks?
- [Disk Contents formats](backlog/disk-contents-formats.md): which file formats does the preview recognise, against A2FileCmd and Casso?
- [Making POM2 known](outreach.md): where can it be presented, what may be claimed, and with which text?

## Designs and plans

Their status notes separate completed work from proposals; the implementation
itself is described through DEV.md.

- [Le Chat Mauve](chatmauve_plan.md): what do the RGB cards do, rule by rule, and what is still open?
- [Printers, round one](printer_plan.md): why is the ImageWriter built this way, and what should a volunteer with a real one test?
- [Printers, round two](printer_plan_2.md): how were the Epson, Diablo and PostScript heads and the Workstation Card derived, and what is left?
- [ADTPro Server](adt_server_plan.md): how does POM2 serve a real or emulated Apple II over serial, Ethernet or cassette, and what remains?

## Measuring a real machine

- [//e calibration disk](calibration_disk.md): how does an owner run and photograph it, and how is the result read?
- [//c calibration disk](calibration_disk_iic.md): the same for a //c, with Le Chat Mauve's adapter first.
- [Measurement disk](measurement_disk_plan.md): what could one results disk measure, what is already settled, what must the owner decide?

## Evidence: compatibility runs

- [woz-a-day, 2026-11-24](audits/woz-a-day-2026-11-24.md): which of 2245 titles boot in POM2, MAME and AppleWin?
- [WOZ matrix, 2026-12-15](audits/woz-matrix-2026-12-15.md): how do 200 titles boot by machine (II+, //e, //c, PAL), title by title?
- [Protected disks, 2026-10-12](audits/protected-disks-2026-10-12.md): how far did Captain Goodnight and Prince of Persia get? Not completed games or hardware certification.
- [Libretro, 2026-11-23](audits/libretro-compatibility-2026-11-23.md): do twelve scenarios pass through a headless frontend, and how fast do they load?
- [AppleWin's closed bugs](audits/applewin-closed-bugs-2026-12-12.md): which of its 342 apply to POM2, and which were tried?
- [Casso and POM2](audits/casso-pom2-comparison-2026-12-12.md): what does each do better, and what would settle the rest?
- [Casso peripheral scenarios](audits/casso-peripheral-scenarios.md): what did each card scenario show in POM2, and how is it replayed?
- [Casso card evidence, 2026-12-10](audits/casso-cartes-2026-12-10.md) (French): what was measured for Troll Sports Math, Print Shop and the cards?
- [Non-IIgs parity](audits/non-iigs-parity-2026-10-17.md): which gaps against other emulators were closed, and which stay open?

## Evidence: ROMs, sources and citations

- [ROM dumps against MAME](audits/rom-dumps-vs-mame-2026-11-07.md): is each file in `roms/` the chip it claims to be?
- [ROM gaps against MAME](audits/rom-gaps-vs-mame-2026-11-23.md): which dumps does MAME list that POM2 does not have?
- [Hardware sources, 28 December](audits/sources-research-2026-12-28/README.md): what was collected, how is it searched offline, and what does it say on the IWM rev B?
- [Its second pass](audits/sources-research-2026-12-28/supplement.md): what do the further sources say on SSC/Liron at `$C800`, mice and Epson bit 7?
- [Its decisions](audits/sources-research-2026-12-28/decisions.md): which reading did POM2 take for each chip (Sony, Ethernet, 6522, 6551, TMS9918A, CFFA, printers…), and why?
- [Sources research, 10 December](audits/sources-research-2026-12-10/README.md): which [F], [E] and [D] claims could be raised? By domain, the evidence found and what was applied:
  - video: [report](audits/sources-research-2026-12-10/video_report.md), [applied](audits/sources-research-2026-12-10/video_applied.md)
  - RGB and graphics cards: [report](audits/sources-research-2026-12-10/rgbcards_report.md), [applied](audits/sources-research-2026-12-10/rgbcards_applied.md)
  - sound: [report](audits/sources-research-2026-12-10/sound_report.md), [applied](audits/sources-research-2026-12-10/sound_applied.md)
  - storage: [report](audits/sources-research-2026-12-10/storage_report.md), [applied](audits/sources-research-2026-12-10/storage_applied.md)
  - CPU, memory and system cards: [report](audits/sources-research-2026-12-10/cpucards_report.md), [applied](audits/sources-research-2026-12-10/cpucards_applied.md)
  - network: [report](audits/sources-research-2026-12-10/network_report.md), [applied](audits/sources-research-2026-12-10/network_applied.md)
  - printers and their interfaces: [report](audits/sources-research-2026-12-10/printers_report.md), [applied](audits/sources-research-2026-12-10/printers_applied.md)
  - ADTPro and cassette: [report](audits/sources-research-2026-12-10/adtcassette_report.md), [applied](audits/sources-research-2026-12-10/adtcassette_applied.md)
- [Claims that name a source, 2026-12-25](audits/provenance-named-sources-2026-12-25.md): how many claims still have no grade, and which contradicted their source?
- [Upstream citations, 2026-12-20](audits/parite-citations-2026-12-20.md): which comments do not match the MAME code they cite?
- Which divergences from MAME were found, and what is unsettled (French), in [`apple2e.cpp`](audits/parite-apple2e-2026-11-01.md),
  [`floppy.cpp`](audits/parite-floppy-2026-11-01.md), [clock, network, printer and serial](audits/parite-queue-clock-net-printer-2026-11-01.md)?

## Reviewing the code

Three standing briefs say how a review is run. A dated report is one pass of
one of them: it records what was true on its date.

- [Bug hunt](audits/BRIEF-bug-hunt.md): how are defects hunted, and each checked before it is fixed?
- [Upstream parity](audits/BRIEF-parite-amont.md) (French): how is a citation of another emulator checked against the revision it names?
- [Provenance](audits/BRIEF-provenance.md) (French): how is a hardware claim with no source traced?

The bug hunts kept here answer: what was found, what pins it, and what stayed
open or unknown? The [CHANGELOG](../CHANGELOG.md) has the fixes.

- [2026-11-01, rounds 2 to 6](audits/bug-hunt-2026-11-01-round2.md): which points and weak tests are deferred, and what would settle the unknowns?
- [11-25](audits/bug-hunt-2026-11-25.md): Libretro storage and run time, desktop fixes, build and CI before v1.2.4.
- [12-12](audits/all-pom2-bug-hunt-2026-12-12.md): all of POM2, three rounds.
- [12-14](audits/bug-hunt-2026-12-14.md): snapshots, two processes on one image, debugger, Paint, AY chips.
- [12-19](audits/bug-hunt-2026-12-19.md): twenty slices; which reports were declined, and why?
- [12-20](audits/bug-hunt-2026-12-20.md): twenty more; which behaviours had no automated test?
- [12-22](audits/bug-hunt-2026-12-22.md): accelerators and clocks, media write-back, security; decisions on conflicting sources.
- [12-24](audits/bug-hunt-2026-12-24.md): the code against better documents, first round.
- [12-24, rounds 2 and 3](audits/bug-hunt-2026-12-24-rounds-2-3.md): file systems, archives and more, against documents.
- [12-25, round 4](audits/bug-hunt-2026-12-25.md): places that admitted a doubt or cited only an emulator; Ethernet, E-Z Color.
- [12-25, round 5](audits/bug-hunt-2026-12-25-round-5.md): ROM claims read on the bytes, and DEV.md against the code.
- [12-25, round 6](audits/bug-hunt-2026-12-25-sources.md): primary sources from the net; Workstation Card, 3.5" tracks.
- [12-25, round 7](audits/bug-hunt-2026-12-25-round-7.md): more primary sources; speaker, ProFile.
- [12-30](audits/bug-hunt-2026-12-30.md): 65C02, WOZ writes, CP/M files, Z8530.
- [12-30, round 2](audits/bug-hunt-2026-12-30-round2.md): hard disk card writes cut by a reset, sparse ProDOS files.
- [12-30, round 3](audits/bug-hunt-2026-12-30-round3.md): Super Serial Card over telnet, //c Plus ROM reads, sessions.
- [12-30, round 4](audits/bug-hunt-2026-12-30-round4.md): CFFA settings, No-Slot Clock, `$C800` conflicts, 65C02 bus reads.
- [12-30, round 5](audits/bug-hunt-2026-12-30-round5.md): Workstation Card interrupts, speech chips, built-in network, Videoterm.
- [12-30, round 6](audits/bug-hunt-2026-12-30-round6.md): IWM windows, Hayes modem, ImageWriter I, Applicard, SC-01A.
- [12-30, round 7](audits/bug-hunt-2026-12-30-round7.md): WOZ and flux images, disk recovery, Epson heads, 6845.
- [12-30, round 8](audits/bug-hunt-2026-12-30-round8.md): wide WOZ tracks, 6522 T1, undocumented NOPs, E-Z Color.
- [2027-01-01](audits/bug-hunt-2027-01-01.md) covers Libretro, debugger imports, WOZ reports and Markdown references.
- [45 additional cases on 1 January 2027](audits/bug-hunt-2027-01-01-round2.md) cover host text, Libretro, debugger imports and archives.
- [100 boundary cases on 1 January 2027](audits/bug-hunt-2027-01-01-round3.md) cover recordings, preferences, breakpoint conditions and timing.
- [100 storage and archive cases on 1 January 2027](audits/bug-hunt-2027-01-01-round4.md) cover ProDOS folder sync, Squeeze, Binary II and AppleSingle.
- [100 GROUiK Paint type cases](audits/bug-hunt-2027-01-01-round14.md) check page-sized characters across modes, Stamp, Undo and Redo.
- [100 GROUiK Paint save cases](audits/bug-hunt-2027-01-01-round13.md) cover file tags, overwrite confirmation, cancellation and failed saves.
- [100 GROUiK memory bank cases](audits/bug-hunt-2027-01-01-round12.md) cover CPU reads, Hex writes, absent RamWorks banks and language card navigation.
- [100 GROUiK Beam Inspector cases](audits/bug-hunt-2027-01-01-round11.md) cover frame joins, visible switch markers and raw PAL and NTSC blanking cycles.
- [100 GROUiK sprite and paste cases](audits/bug-hunt-2027-01-01-round10.md) cover HGR blends, repeated DHGR stamps, undo and selection placement.
- [100 GROUiK listing and breakpoint input cases](audits/bug-hunt-2027-01-01-round9.md) cover branch predictions, numeric labels and banked ranges.
- [100 GROUiK Paint history and breakpoint cases](audits/bug-hunt-2027-01-01-round8.md) cover conflicting edits, range activation and labels across builds.
- [100 GROUiK editing cases on 1 January 2027](audits/bug-hunt-2027-01-01-round7.md) cover HGR editing, assembly, listing navigation, operand addresses and compact Hex windows.
- [100 GROUiK workflow cases on 1 January 2027](audits/bug-hunt-2027-01-01-round6.md) cover rebuilt disks, laptop layouts, memory viewers, ACME and a separate PAL replay.
- [100 document and BASIC cases on 1 January 2027](audits/bug-hunt-2027-01-01-round5.md) cover AppleWorks, preview exports and BASIC listings.

## History

- [CHANGELOG](../CHANGELOG.md): what changed, and when?
- [Release notes](releases/README.md): what did each tagged package, desktop or Libretro, announce?
- [Archive](archive/README.md): what did a finished effort find? Not maintained; part of it is in French. By file name in `archive/`:
  `bug-hunt-*`, `all-pom2-*` and `core-*` (closed hunts), `parite-*` and `provenance-P*` (reports of the other two briefs),
  `extension-cards-*`, `mockingboard_mame_audit`, `reset-wiring-*`, `fujinet_plan`, `corpus-*`, `protected-woz-three-way-*`,
  `retrobios-gap-*`, `todo-risk-*` (old coverage and size figures: remeasure), and old changelogs and TODO snapshots.

## Files that are not pages

- In `docs/`: Apple's technical notes (`Apple 2 Tech Notes 1993 03.pdf`), the Videx Lower Case Chip manual (PDF),
  the Eve's PLA dump (`Chat_Mauve_eve_PLA.jed`), the render captures (`img/`) and the project's web page (`site/`).
- What ships: [package manifest](../packaging/bundle.manifest), [ROM inventory note](../packaging/roms_README.txt),
  [curated disks](../packaging/disks/README.txt), [Raspberry Pi guide](../packaging/raspberry/README.md).
- Working folders: [host folder](../prodos_folder/README.txt), [Floppy Emu](../floppyemu/README.txt),
  [mechanical sound samples](../roms/floppy_samples/README.txt).

## Keeping it true

When changing behavior, update the user-facing page, its technical/domain
contract and affected integrated help together. Use the actual source tables
(`SystemProfile`, `SlotCardCatalog`, `RomCatalog`, session schemas and public
headers) rather than copying an old audit's counts or pending-feature list.
Everything is in English except the pages marked French and part of the archive.

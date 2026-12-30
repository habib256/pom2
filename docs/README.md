# POM2 documentation

The reference pages describe the current source checkout, including untagged
changes. Downloaded packages follow their own release notes. Dates on audits,
measurements and plans identify the evidence they record; they do not assert
that the current candidate has repeated those runs.

## Using and embedding POM2

| Subject | Reference |
|---|---|
| Installation, controls, machines, media and builds | [User guide](USER-GUIDE.md) |
| Building the RetroArch core, installing firmware and playing Dirtbike | [Libretro core](../libretro/README.md) |
| Docking presets, interface accents and zoom | [Workspace](USER-GUIDE.md#arrange-the-workspace) |
| Screenshot format, output/configuration directories and settings edits | [Screenshots and settings](USER-GUIDE.md#screenshots-and-settings) |
| Image formats, automatic drive selection and conversion limits | [Media and drives](USER-GUIDE.md#pick-the-right-image-and-drive) |
| Local disk-image selection in the browser, upload limits and preserving changes | [Browser disk import](USER-GUIDE.md#browser-disk-import) |
| Supported session devices, firmware, detached media, automatic resume and refusal troubleshooting | [Session contract](session-format.md) |
| Bank-qualified stops, register conditions, instruction assembly, symbols, profiling and source maps | [Debugger guide](debugger-banks.md) |
| Rendering algorithms and captured examples | [Graphics comparison](graphics_modes_comparison.md) |
| Hardware abstraction and intentional limits | [LLE/HLE matrix](lle_vs_hle.md) |
| Printer identification, CLI and HTTP controls | [Printer detection](printer-detection.md) |
| Desktop loopback HTTP routes, limits and examples | [AI control server](../DEV.md#ai-control-server-aicontrolserver) |
| Installed C++ facade and consumer recipe | [SDK](SDK.md) |
| Profiling and optimization methodology | [Performance](PERFORMANCE.md) |
| The project's rules, with their reasons | [Conventions](conventions.md) ([in short](../CLAUDE.md)) |
| Which files own which subsystem | [Subsystem map](subsystem-map.md) |
| Memory map, profiles, default slots, resets, keys, CLI | [Machine reference](machine-reference.md) |
| Calibration disks for a real machine and its monitor | [//e](calibration_disk.md), [//c](calibration_disk_iic.md) |
| Internal architecture and implementation contracts | [Developer reference](../DEV.md) |
| Presenting POM2: places, claims, ready-to-use texts | [Making POM2 known](outreach.md) |

The SDK example is [a standalone CMake consumer](../examples/pom2_core_consumer/CMakeLists.txt)
with [a small C++ host](../examples/pom2_core_consumer/main.cpp).
The application session/debugger workflows are separate from that public facade.

## Work, decisions and evidence

[TODO](../TODO.md) owns the action queue and links every domain backlog:
CPU/memory, display, audio, storage, cards, cassette, network, input, UI/debugger,
WebAssembly, architecture, validation and parked projects, plus release gates.
[Scope decisions](decisions/project-scope.md) distinguish core, supported,
frozen and deliberately excluded behavior. A historical bug report in a
backlog requires current verification before being treated as an open defect.

| Evidence | How to read it |
|---|---|
| [Parity dashboard](audits/emulation-parity.md) | Current implementation boundaries with dated reference grades |
| [Hardware sources, 28 December](audits/sources-research-2026-12-28/README.md) · [Second pass](audits/sources-research-2026-12-28/supplement.md) | IWM rev B timing, SSC/Liron at `$C800`, Disk II, mouse and printer regressions, offline search |
| [Hardware decisions, 28 December](audits/sources-research-2026-12-28/decisions.md) | Sony /TACH, Ethernet status and PTIMER, 6522 timers, 6551 and keyboard interrupts, Liron unit numbers, Epson dots, Passport MIDI, ImageWriter II recordings |
| [Non-IIgs implementation report](audits/non-iigs-parity-2026-10-17.md) | Implemented work, remaining contracts and separate dated validation runs |
| [Extension-card review](audits/extension-cards-2026-10-17.md) | Card contracts; later capability corrections are marked explicitly |
| [Software corpus](test_corpus.md) | Manual/integration targets, configurations and observed milestones |
| [Bug hunt, 14 December](audits/bug-hunt-2026-12-14.md) | Twenty-seven findings over the code since the 12th |
| [AppleWin's closed bugs](audits/applewin-closed-bugs-2026-12-12.md) | The 342, sorted and tried; ten defects of POM2 they found |
| [Casso and POM2](audits/casso-pom2-comparison-2026-12-12.md) | Release and source comparison, Print Shop and protected disk replays, and open validation questions |
| [Protected-disk runs](audits/protected-disks-2026-10-12.md) | Recorded gameplay milestones, not completed-game or hardware certification |
| [Mockingboard review](mockingboard_mame_audit.md) | Pinned-source comparison and the measurements made during that review |
| [Risk measurements](audits/todo-risk-2026-09-05.md) | Historical coverage/size figures; remeasure before using them |
| [Documentation reconciliation](audits/documentation-2026-10-20.md) | Scope, source checks, corrections and limits of the documentation review |
| [Libretro compatibility](audits/libretro-compatibility-2026-11-23.md) | Twelve scenarios through a headless Libretro frontend, with the loading times of that run |
| [Sirius Joyport](hardware/sirius-joyport.md) | What the Atari side emulates, and how it was validated |

Three standing briefs say how a review of this code is run, and each dated
report in [audits/](audits/) is one pass of one of them:

| Brief | Its reports |
|---|---|
| [Upstream parity](audits/BRIEF-parite-amont.md): every citation of another emulator checked against the revision it names | `audits/parite-<subsystem>-2026-11-01.md`, and the four `parite-queue-*` batches |
| [Provenance](audits/BRIEF-provenance.md): claims about the hardware that carry no source | [P1a](audits/provenance-P1a-guess-arbitrary-2026-11-06.md), [P1b](audits/provenance-P1b-approximate-tuned-2026-11-06.md), [P2](audits/provenance-P2-unverified-2026-11-06.md), [P3](audits/provenance-P3-datasheets-2026-11-06.md), [P5a](audits/provenance-P5a-measured-2026-11-06.md), [P5b](audits/provenance-P5b-measured-2026-11-06.md), [named sources, 12-25](audits/provenance-named-sources-2026-12-25.md) |
| [Bug hunt](audits/BRIEF-bug-hunt.md): defects, each checked against the code before it is fixed | [2026-11-01](audits/bug-hunt-2026-11-01-round2.md), [11-07](audits/bug-hunt-2026-11-07.md), [11-17](audits/bug-hunt-2026-11-17.md), [11-18](audits/bug-hunt-2026-11-18.md), [11-19](audits/bug-hunt-2026-11-19.md), [11-25](audits/bug-hunt-2026-11-25.md), [12-04](audits/bug-hunt-2026-12-04.md), [12-09](audits/all-pom2-bug-hunt-2026-12-09.md), [12-12](audits/all-pom2-bug-hunt-2026-12-12.md), [12-14](audits/bug-hunt-2026-12-14.md), [12-17](audits/bug-hunt-2026-12-17.md), [12-19](audits/bug-hunt-2026-12-19.md), [12-20](audits/bug-hunt-2026-12-20.md), [12-22](audits/bug-hunt-2026-12-22.md), [12-23](audits/bug-hunt-2026-12-23.md), [its second](audits/bug-hunt-2026-12-23-round2.md) and [third rounds](audits/bug-hunt-2026-12-23-round3.md), [12-24](audits/bug-hunt-2026-12-24.md) and [its rounds 2 and 3](audits/bug-hunt-2026-12-24-rounds-2-3.md), [12-25](audits/bug-hunt-2026-12-25.md) and [its fifth round](audits/bug-hunt-2026-12-25-round-5.md); the single-subject ones are in [audits/](audits/); on the core alone, [the hunt](audits/core-bug-hunt-2026-11-09.md), [its consolidation](audits/core-consolidation-2026-11-09.md) and [the priorities drawn from it](audits/core-priorities-2026-11-17.md), [12-25, sources](audits/bug-hunt-2026-12-25-sources.md), [12-25, round 7](audits/bug-hunt-2026-12-25-round-7.md), [12-30](audits/bug-hunt-2026-12-30.md) and [its second](audits/bug-hunt-2026-12-30-round2.md) , [third](audits/bug-hunt-2026-12-30-round3.md), [fourth](audits/bug-hunt-2026-12-30-round4.md), [fifth](audits/bug-hunt-2026-12-30-round5.md), [sixth](audits/bug-hunt-2026-12-30-round6.md), [seventh](audits/bug-hunt-2026-12-30-round7.md) and [eighth rounds](audits/bug-hunt-2026-12-30-round8.md) |

A dated report records what was true on its date. The two briefs with French
names, and the parity reports, are written in French; everything else here is
in English.

The [FujiNet](fujinet_plan.md), [Chat Mauve](chatmauve_plan.md),
[first printer](printer_plan.md), [second printer](printer_plan_2.md),
[real-hardware host (ADT / VSDrive)](adt_server_plan.md) and
[measurement disk](measurement_disk_plan.md) plans
retain design rationale and original proposals. Their status notes and current
DEV/domain entries distinguish completed work, bounded research and proposals.

## Distribution and maintenance

- [Package manifest](../packaging/bundle.manifest), [ROM inventory note](../packaging/roms_README.txt),
  [curated disks](../packaging/disks/README.txt) and [Raspberry Pi guide](../packaging/raspberry/README.md).
- [Host-folder instructions](../prodos_folder/README.txt), [Floppy Emu folder](../floppyemu/README.txt)
  and [mechanical sound samples](../roms/floppy_samples/README.txt).
- [Contributing](../CONTRIBUTING.md), [security policy](../SECURITY.md),
  [third-party notices](../THIRD-PARTY.md) and [build, versions and packages](distribution.md).
- [Release notes](releases/README.md) describe tagged packages;
  [archived documents](archive/README.md) preserve earlier evidence.
  [CHANGELOG](../CHANGELOG.md) records implemented changes.

When changing behavior, update the user-facing page, its technical/domain
contract and affected integrated help together. Use the actual source tables
(`SystemProfile`, `SlotCardCatalog`, `RomCatalog`, session schemas and public
headers) rather than copying an old audit's counts or pending-feature list.

# Casso and POM2 — 2026-12-12

POM2 has the stronger case for PAL demos, inspecting emulated hardware, and
running the same Apple II workload across desktop, headless, browser and
RetroArch frontends. Casso has the stronger workflow for acquiring disks
from a physical Apple II and integrating assembly and disk editing on
Windows. The available evidence supports those choices. A general ranking of
NTSC fidelity, storage reliability or host performance would require common
measurements on both programs.

## Versions and method

- **Casso** [v1.34.0](https://github.com/relmer/Casso/releases/tag/v1.34.0),
  source revision [`52d122bd`](https://github.com/relmer/Casso/tree/52d122bd58760c7bd8113552a3e5f09fd7183c3b).
  Its published Windows x64 Release CI and its source are the references for
  the complete application. Its ImageWriter interpreter and raster were
  compiled locally on macOS ARM with a standard-library header in place of
  the Windows precompiled header and a no-op unused-parameter macro. The
  interpreter and raster logic were unchanged.
- **POM2** [v1.3.2](https://github.com/habib256/pom2/releases/tag/v1.3.2) is
  the public release. The source reviewed was `75cf72be`. The two local
  peripheral tests were compiled from that checkout against the existing
  native test archive. The existing corpus executable reports its own
  revision, `de433896`. These runs describe those binaries and fixtures.
- The complete Windows Casso executable, Windows POM2 packages, and a
  physical Apple II were outside the local run. Accordingly, UI comparisons
  describe shipped workflows and host performance remains unmeasured.

## Findings by use

| Use | POM2 | Casso |
|---|---|---|
| PAL demos | Three PAL profiles, with 312 lines and 20,280 cycles per frame. The DIX checks cover the //e and //c. | The Apple II scanner and timing implementation reviewed use 262 lines. There is no comparable PAL machine profile in the release. [Casso video timing](https://github.com/relmer/Casso/blob/v1.34.0/CassoEmuCore/Machines/Apple2/Common/VideoTiming.h) |
| Protected 5.25-inch images | The older libretro study recorded 2,230 successful first screens from 2,245 WOZ titles, against AppleWin and MAME. It is the broader published boot dataset in this comparison. [Corpus study](woz-a-day-2026-11-24.md) | Supports quarter tracks and WOZ 2.1 flux, including named titles such as Minotaur, Fly Wars, Cyclod and Jellyfish. The Windows CI includes a Karateka boot test that checks head movement into content tracks. Casso was outside the 2,245-title study. [Flux notes](https://github.com/relmer/Casso/blob/v1.34.0/README.md#2026-10-03--130-woz-21-flux-supportgreat-scott) |
| Physical disk acquisition | Reads existing A2R, WOZ and MOOF media, and offers an ADTPro/VSDrive host. Its open validation work includes transfers with a physical //e or //c. [POM2 physical transfer work](../backlog/storage.md#storage-019) | CassoLink brings physical drives into Explorer. It offers batch intake, duplicate detection, boot checks, thumbnails and protected-disk capture to WOZ. The v1.34 wizard walks through initial connection. This is the more integrated workflow described by the projects. [CassoLink](https://github.com/relmer/Casso/blob/v1.34.0/README.md#cassolink-emptying-the-shoebox) |
| Working with disk contents | DOS, ProDOS and CP/M command-line tools, mounted ProDOS host folders, archive and remote-media handling, and in-app catalog and preview. With Disk II, a documented test replaces the backing file, explicitly reloads it and then saves from the still-running guest. [Media guide](../USER-GUIDE.md#pick-the-right-image-and-drive) · [Round trip](casso-cartes-2026-12-10.md#disque-dos-33-modifié-pendant-lexécution) | Explorer integrates image browsing, disk inspection and physical devices. CassoCli supports file, sector and block operations. Its source includes scenarios that rebuild an image from the host and verify the replacement in the running guest, plus tests for whole-image preservation when a write fails. [CLI](https://github.com/relmer/Casso/blob/v1.34.0/docs/Assembler.md) · [Shared image scenarios](https://github.com/relmer/Casso/blob/v1.34.0/ScenarioTests/GuestVisibleSharedImageTests.cpp) |
| Development loop | Banked debugger, step back, beam and flux inspectors, memory heatmap, symbols/source mapping, a C++ SDK and finite headless runs. Stronger fit when the problem spans CPU, video or disk timing. [Debugger](../debugger-banks.md) · [SDK](../SDK.md) | AS65-oriented command-line assembler and a Merlin absolute subset with six byte-compared reference objects. The CLI assembles and runs code, edits the target disk and launches the emulator. Stronger fit when assembling and updating images dominates the workflow. [Assembler](https://github.com/relmer/Casso/blob/v1.34.0/docs/Assembler.md) |
| Peripheral breadth | Broad coverage of accelerators, Z80 and CP/M, video and sound cards. The abstraction matrix gives the boundary of each model. [POM2 card models](../lle_vs_hle.md) | The v1.34 release adds a Sider workflow spanning its emulator, SiderWare and physical drives in Explorer. ProFile, Apple 3.5 Disk Controller, SCSI and printer coverage deserve comparison at the firmware and application levels. [Casso v1.34.0](https://github.com/relmer/Casso/releases/tag/v1.34.0) · [Existing POM2 scenarios](casso-peripheral-scenarios.md) |
| Distribution | Desktop builds for Linux, macOS and Windows, Raspberry Pi packages, a browser frontend and a libretro core. [POM2 releases](https://github.com/habib256/pom2/releases/tag/v1.3.2) | Windows x64 and ARM64, signed MSIX and portable archives, with a Windows Explorer workflow. [Casso releases](https://github.com/relmer/Casso/releases/tag/v1.34.0) |

Both projects publish CPU tests derived from Klaus Dormann and Tom Harte.
Their Harte testing emphasizes final state and total instruction cycles.
Casso's core provides an in-flight bus-cycle estimate for mapped accesses.
Neither project's cited checks establish complete per-cycle bus equivalence.
The Casso release's Windows x64 Release job reports **12,738 of 12,738** unit
tests passed. The workflow explicitly leaves the separate scenario executable
out of that job. POM2 CI for `75cf72be` was queued when checked. These are CI
observations for specific revisions. [Casso CPU source](https://github.com/relmer/Casso/blob/v1.34.0/CassoCore/Cpu6502.h) ·
[Casso Windows job](https://github.com/relmer/Casso/actions/runs/48906654338/job/150429993517) ·
[Casso workflow](https://github.com/relmer/Casso/blob/v1.34.0/.github/workflows/ci.yml) ·
[POM2 CPU test](../../tests/tomharte_cpu_test.cpp) ·
[POM2 CI run](https://github.com/habib256/pom2/actions/runs/49010733324)

## Replayed cases

**Color Print Shop.** Both engines received the same 2,097-byte captured
stream from Casso v1.34.0. On Casso's native grid, read columns 0–1279 and
rows 24, 26, …, 38 in row-major order using `PrintRaster::GetCell`.
The resulting 10,240 bytes had SHA-256
`fc52d9b9fcf7bc07fce86251cafed8a3645a5a189874f059ac3d278e38595a00`.
The POM2 test computed the same digest with carriage-return auto-feed
disabled and the ribbon bits mapped to Casso's encoding. It also checked each
color pass in its own coordinates with POM2's default feed setting. The
agreement concerns ink strikes for this stream and configuration. Default
feed positions and the appearance of ink on paper are separate measurements.
[Casso capture](https://github.com/relmer/Casso/blob/v1.34.0/specs/015-printer-support/captures/printshop-color-testpage.bin) ·
[POM2 test](../../tests/printshop_capture_test.cpp)

**Troll Sports Math.** The fixture SHA-256 was
`d8f5e3e7a0ace326689af0afd16503c4327b1f38d3db3d233c4877e1948dfc1f`.
POM2 reached the name prompt on the internal //c Plus drive at 38,002,137
guest CPU cycles, and on the //e + Liron at 28,003,590. With the base Casso
power-on RAM pattern, both configurations reproduced Casso's published
`35B52330` HGR signature. The standard POM2 pattern produced `E2042ED4`,
the MAME reference. Forty untouched bytes in non-displayed HGR cells account
for the difference. The Casso fingerprint comes from its published scenario
and was reproduced on POM2 in this run. The two POM2 configurations use
different firmware and their cycle counts cannot rank the two emulators.
The Liron run logged a 3.5-inch write underrun and still passed the prompt and
snapshot assertions. [Casso scenario](https://github.com/relmer/Casso/blob/v1.34.0/ScenarioTests/Floppy35BootTests.cpp) ·
[POM2 test](../../tests/troll_sports_math_test.cpp) ·
[Earlier comparison and fixture provenance](casso-cartes-2026-12-10.md#sources-et-écart-constaté)

**PAL demo corpus.** The existing POM2 runner passed four titles and all nine
checks with zero skips, including the DIX menu, DIGIDREAM SID and OLDSKOOL
on PAL profiles, and Deater's Hectic on //e. This was the POM2-only control.
The SmartPort probe emitted non-ProDOS-format warnings for the DIX image and
the expected frames were still reached. [Corpus manifest](../../tests/corpus/corpus.manifest)

```sh
POM2_PRINTSHOP_CAPTURE=/path/to/printshop-color-testpage.bin \
  ctest --test-dir build --output-on-failure -R '^printshop_capture$'
POM2_TROLL_WOZ=/path/to/00playable.woz POM2_UNIDISK_ROM=/path/to/unidisk.bin \
  ctest --test-dir build --output-on-failure -R '^troll_sports_math_'
POM2_MEDIA_WRITE_DEFAULT=protected build/pom2_corpus --tag ci
```

## What would settle the remaining comparison

Run both release executables on the same Windows machine, with matching
ROM hashes, separate disk copies, real-speed drives, and predefined guest
milestones. Include paired 5.25-inch cases for flux, weak bits and quarter
tracks, 3.5-inch media changes and writes, and a host-edit/guest-save race.
For each title record the boot milestone, a gameplay or application action,
whether the guest save survives restart, and whether the saved file matches
after independent extraction. On a real Apple II measure the CassoLink and
ADTPro workflows separately, including a failed read and an interrupted
transfer. For a CPU timing comparison, collect bus address, R/W, data and
cycle for the same small set of NMOS and CMOS instructions and verify against
an external trace. Report experimental performance only once the work and
emulated time are matched.

# Bug hunt over all of POM2, code and docs — 2026-12-12

Ten reviewers, one slice each, read-only under `BRIEF-bug-hunt.md`, three
days after the six rounds of `all-pom2-bug-hunt-2026-12-09.md`. Each was told
to start with what had changed since (about 35 000 lines: the disk previews,
the Apple SCSI card, the UniDisk processor, the NMOS discarded reads, the
SSI263 deadline) and to try to break its own findings before reporting them.
Every finding was read again against the code before it was fixed. The "why"
of each fix is in its comment and in the `CHANGELOG.md` entry of this date.

## Slices

| # | Slice | Findings | Doc corrections |
|---|---|---|---|
| 1 | Guest file systems, catalogs, containers, host disk tools | 8 | 4 |
| 2 | File previews of Disk contents | 11 | 5 |
| 3 | SCSI, ProFile, UniDisk, Liron, SmartPort, hard disks | 6 | 11 |
| 4 | CPUs, memory, bus, debugger | 2 | 9 |
| 5 | Disk II, media pipeline, Disk Inspector | 3 | 5 |
| 6 | Sound cards and audio | 4 | 13 |
| 7 | Video, editors, user interface | 6 | 12 |
| 8 | Network, serial, ADTPro, printers | 3 | 9 |
| 9 | Sessions, SDK, libretro, CLI, settings | 7 | 10 |
| 10 | Documentation, build, CI, packaging, browser | 6 | 20 |

Slices 3 and 9 found the SCSI command overflow independently; so did 3 and 9
the missing turbo, 7 and 9 the missing Abstraction Levels row.

## Fixed, and what pins it

| Finding | Pin |
|---|---|
| Own Disk II sequencer: the load held for `STA $C08D,X`'s false read, one write phase in four corrupt | `diskii_own_sequencer` (bursts with the false read) |
| FLUX tracks of a WOZ 2.1 absent from Disk contents | none: needs a WOZ 2.1 fixture with flux tracks |
| Formats: write splices painted non-standard or damaged | `disk_format_map` (`splices`) |
| NMOS discarded reads counted by the debugger and the heatmap | `debugger` (`testDiscardedFetchesAreNotReads`), `memory_heatmap` (NMOS turn) |
| Pointer and operand reads stamped one or two cycles early | `m6502_undoc_access_timing` |
| A disk refused for two entries of one name; unreadable entries ending a comparison; MacBinary 140 KB; unbounded read of a crafted catalog | `disk_catalog_navigation` (`decorated`) |
| DOS 3.3 lookup taking the first spelling; leftover pairs; title lines blocking `put` | `dos33_disk_fs` (`testCaseOfNames`, `testLeftoverPairs`) |
| CP/M read by the listed name | none of its own (`cpm_disk_fs` covers the rest of the lookup) |
| Previews: a malformed file aborting the whole browser tab | none: checked by hand in node; the WASM job only builds it |
| Previews: BASIC with bytes after the program; a name overriding the type; machine code as Bank Street Writer; a picture called SHAPES; nested `@IF` | `disk_file_preview` |
| Previews: a film refused for a neighbouring file; Paintworks a little too long; text, cells and PNG data without a bound | none of their own: the sample films and formats still read (`disk_preview_media`, `disk_preview_formats`) |
| ShrinkIt archive of 60 names that cut to one | none: the counting rule is the existing folder test's |
| Extraction without type or load address | none: an ImGui file dialog |
| SCSI: CDB run past its bytes from a crafted record; a disk ejected mid-write; the status byte | `apple_scsi_firmware` (`busAndRecords`, no ROM needed) |
| SCSI and UniDisk ROMs unknown to the import | `rom_fetch` |
| UniDisk processor stopped for good; its eject behind the bay's back | `unidisk_control` for the eject; none for the reset |
| Liron record `LIR3` after any block | none: the rule is one condition |
| `POM2 game.hdv` beside a plugged SCSI or DAN ][ card; their turbo and lamps | none: GUI paths |
| SSI263 anchors missing from sessions and SDK states | `ssi263_smoke`, `session_catalog` (`SSIPACE`) |
| SFX preview silent when stopped, and flat | `sfx_preview` |
| `free()` on the audio thread (Porte Parole, TMS5220, cassette) | none: `EventRing`, as the other cards |
| CTRL-X after the paper moved | `imagewriter_paper` (`testCancelAfterThePaperMoved`) |
| Self-test rows wrapping in proportional pitch | `imagewriter_techref` |
| NAT discovery filling the queue | `builtin_nat` (5c) |
| VidHD: RESET while paused; first frame of a session saved paused; the Card Monitor while held | `vidhd_card` (the first two) |
| Abstraction Levels: no row for the SCSI card, the built-in NAT denied | `abstraction_catalog` |
| View ▸ Layout: the list replaced while it is walked | none: an ImGui menu |
| No-Slot Clock and E-Z Color jumper changed without the lock or the journal's end | none: panel code |
| Browser: a push after a failed read | none: no test makes the read fail |
| GCC / MSVC build of the previews; release job without the guest disks; 18 conditional tests outside the ratchet; licence texts | the CI legs; `tools/ctest_registered.txt` |

## Left open

- **Two VidHDs, one paused**: the Apple II Screen holds for either. It goes
  with the card-side memory copy (DISPLAY-017).
- **A WOZ with one undecodable sector in track 1** has no catalog at all, and
  one with any undecodable sector no ProDOS, DOS or CP/M view.
- **A session saved while a UniDisk ran its own code** needs
  `roms/unidisk.bin` on the machine that loads it; the log now says so.

## Closed after the report, on the owner's word

- **Selecting a film** no longer freezes the window (it took up to 1.4 s, about
  2 s in the browser): the player runs a few milliseconds a frame. Pinned by
  `disk_preview_media`, which compares a film read in slices with one read whole.
- **Bank Street Writer** text is shown as stored; it went through the French
  character table and `@` came out as `a`. The French letters are a *View as*
  choice, for any text. Pinned by `disk_file_preview`.
- **Quit with the printer deselected or out of paper** prints what its input
  buffer holds. Pinned by `imagewriter_paper`.
- **SCSI reset.** A RESET or a power cycle in the middle of a WRITE frees the
  bus: the block keeps what it held, where Apple's driver used to complete it
  with filler ([C] 341-0437-A, $CCC7-$CCDA). [F] The real card may lose the
  block: settled by the Rev C schematic (does /RES reach SCSI RST?) or a
  reset in mid-write on a real card. Pinned by `apple_scsi_firmware`.

## What is not known

- SSI 263: whether a phone written late, after INFLECT or RATEINF had
  acknowledged the request, keeps the old deadline, and why the same phone
  rewritten restarts it. [F], settled by a D7 log of R1 then R0 with a 50 ms
  gap on a real SSI 263 AP.
- The 65C02's own discarded reads are not emitted ([D] SingleStepTests shows
  them on WDC and Rockwell parts); `$DC`/`$FC` read the base address here,
  base + X in MAME, the operand in SingleStepTests.
- The P6's write states were compared as a black box: the same bit cells, not
  always the same place inside a cell.

## Not covered

The Paint, Sprite and Text editors, `NtscPostProcessor`, `CrtEffectStack` and
`JoystickInput`; the AI control server, `RomFetch`, `ChildProcess`,
`PostScriptRender` and the PDF export; the MIDI back ends, the 6840 / 6850,
the A.L.F. render and the TMS5220 lattice; `StorageCoordinator`,
`MediaSource`, `FloppyEmuDevice`, `IWMDevice` in depth; the packaging scripts.
None had changed much since the last hunt.

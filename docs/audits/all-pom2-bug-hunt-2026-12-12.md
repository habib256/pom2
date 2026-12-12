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

# Round two, the same day

Ten more reviewers, read-only under the same brief: two re-read the fixes
above, the other eight took what the first round had left uncovered. A finding
was fixed only once it had been read again in the code.

| # | Slice | Findings | Doc corrections |
|---|---|---|---|
| 1 | Review of round one: core and storage | 5 | 3 |
| 2 | Review of round one: previews, printer, interface | 6 | 3 |
| 3 | Paint, Sprite, Text and SFX editors, Page Inspector | 8 | 11 |
| 4 | Render pipelines, keyboard, mouse, joystick, VDP | 8 | 19 |
| 5 | AI server, sockets, downloads, helpers | 8 | 11 |
| 6 | Printer exports, PostScript, NAT, W5100, CS8900A | 8 | 14 |
| 7 | Sound devices, MIDI, recording | 5 | 8 |
| 8 | Storage coordinator, ProDOS host folder, IWM | 6 | 9 |
| 9 | Threads, SDK, libretro, headless | 7 | 6 |
| 10 | Packaging, seldom-read docs, browser | 10 | 20 |

## Fixed, and what pins it

| What | Pin |
|---|---|
| Host folder: sync was on by default, and its tick did nothing | `prodos_host_sync` |
| Host folder: a host file moved in, replaced with its date kept, edited and then passed over, or belonging to another entry was overwritten | `prodos_host_sync` |
| Host folder: a directory in the way failed the whole save; a numbered name lost its type; a second retype was dropped | `prodos_host_sync`, `prodos_volume_smoke` |
| SDK: the Disk II, and a Mockingboard plugged after the accelerator, ran on the accelerated clock; states refused after a motor-off | `pom2_core_harness` |
| SDK: a restored state took a floppy's write protection off; `detachHardDisk` refused on a //c; a 3.5" disk kept the last one's protection; two time zones read two dates | `pom2_core_api`, `pom2_core_hdd`, `pom2_core_harness`; the 3.5" case has none |
| Round one: with Apple's P6, one write left a flag in the state that 1.3.2 refuses | `diskii_own_sequencer` |
| Round one: an indexed store still counted as a read | `debugger` |
| Round one: Formats took a run of `$E7` for a splice | `disk_format_map` |
| Round one: `POM2 game.hdv` could choose a card in slot 3 that cannot boot | none |
| Round one: quit lost the next page's first line, and pages past 32 | `imagewriter_paper` |
| Round one: a VidHD session loaded in place while paused kept the old picture | `vidhd_card` |
| Round one: a PNG with a chunk before IHDR passed the size guard; ProDOS SRC files lost their preview; a DOS name ending in `/` | `disk_file_preview` (the first two) |
| PNG exports reported success on a full disk, over the previous file | `printer_history` |
| PostScript: an error at the end lost the pages before it; a lone CR was a job; the end-of-job wait ran on the host's clock | `postscript_render` (the first two, with Ghostscript) |
| Print screen: proportions and lost columns on every frame but 280 dots | `printer_screen_dump` |
| MIDI: a rewind left notes hanging and mixed two messages | `passport_midi` |
| Warm-up held the buffer ladder off all session; slow motion left the printer and the drive noise late by minutes | `audio_warmup`, `host_pacing_law` |
| A recorded take was lost on Cancel or a failed write | `ay_music_export` (the writer) |
| A web page could type on the guest through the SSC listener; the saves ignored the rebuild gate; JSON `null` was text; a port was forgotten; an error body was cached as a disk | `ssc_tcp_transport`, `ai_control_server_smoke`, `session_machine`, `media_source` |
| AppImage: the file picker loaded the bundle's libraries | `native_file_dialog` (Linux) |
| Linux packages: FujiNet-PC installed without its executable bit | `fujinet_runtime` |
| Paint: Fill leaked round a full-width line | `hgr_paint_fill_edge` |
| Paint: block pastes off the grid, a tool key during a Select, a stale import preview; Sprite keys typed on the Apple II; SFX export overwrote in silence | none: window code |
| Keys typed while the mouse fires were lost | none: window code |
| E-Z Color: blanking lost the fifth-sprite number | `ezcolor_card` |
| Browser: focus, pointer lock, right Alt, a blocked Gamepad API, a disk dropped on a drive picture, a dropped disk in a shared link, one failed save ending automatic resume | `wasm_setup_link` (the link); the others were run in Chrome in round three, below |

## Left open

- **Orbiting the 3D view with the left button also fires** (PB0). Excluding
  it would take the left button's fire away in 3D.
- **An attached, empty hard disk card means no save state** in the SDK
  (said in `libretro/README.md`).
- **Liron sessions saved by a development build of 2026-12-11 or 12**, after
  a 3.5" access, are refused. No release wrote one.

## Closed after this report, on the owner's word

- **A recording nobody stopped is kept at quit**: the WAV and the Mockingboard
  music go to the user data folder as `pom2-<date>.wav` and `.vgm`, as the
  `.mid` takes do.
- **`include/pom2/core.hpp`** says GPL version 3 or later, as `LICENSE` does.

## What is not known

- What a W5100 does with a second DISCON while the first drains.
- Whether FujiNet-PC runs on each Linux distribution, now that it can start.
- What an MX-80 does with `ESC K` past 480 dots; POM2 drops the excess.
- TDRE of a 6850 held in master reset.
- Whether browsers on Windows send a left Ctrl with AltGr; the quick-slot
  chords assume they do.

## Not covered

The Z80 cores and their cards, the Workstation Card and Z8530, Saturn and
`ProfileSwitch.cpp`; `Apple2Display_ChatMauve.cpp`; most of `AyKeysEditor`.
No real RetroArch, Windows or browser run was made by the reviewers of those
slices.

# Round three, the same day

Ten more reviewers under the same brief: two re-read round two, the others
took what the first two rounds had listed as not covered.

| # | Slice | Findings | Doc corrections |
|---|---|---|---|
| 1 | Review of round two: core | 5 | 4 |
| 2 | Review of round two: host and interface | 4 | 3 |
| 3 | Z80 core, CP/M cards and tools | 8 | 6 |
| 4 | Workstation, SCC, Saturn, accelerators, clocks, mouse | 4 | 16 |
| 5 | Profiles, slots, settings, command line, sessions | 8 | 7 |
| 6 | Display painters, video cards, kiosk | 6 | 6 |
| 7 | ADTPro, cassette, serial | 9 | 4 |
| 8 | Debugger, memory tools, recording, AY Keyboard | 6 | 5 |
| 9 | CPU, memory, //c paths, disk images and their saves | 5 | 12 |
| 10 | Documents against the code, CI, the browser | 4 (and CI red on main) | 10 |

## Fixed, and what pins it

| What | Pin |
|---|---|
| Saves: on exFAT (macOS) no new file could be made, the rescue copy of a disk included; a link to an unplugged stick was replaced and reported saved; a file name near 255 bytes could never be saved | `atomic_file_replace`, `media_rescue` |
| 3.5" drive: a write went on into a disk put in meanwhile, or with the motor stopped | `sony35_write_head` |
| HDV card and DAN ][: a disk changed in the middle of a block write got the rest of it, in its boot block or whole | `hdv_register_contract`, `dan2_card` |
| Round two: a host file in a folder the mount did not serve was still overwritten; a retyped text file conflicted with itself | `prodos_host_sync` |
| Round two: "Internal Disks & Media" said a host folder was saved when it was not, and had no tick for it | `prodos_host_sync` (the state it reads) |
| Round two: the SDK clock, once set by the guest, jumped at a summer-time change; a 1.3.2 state took the wrong offset | `pom2_core_harness` (the first) |
| Round two: AltGr typed nothing in a field, in a browser on Windows; a cached disk that starts with text was deleted; a paste begun during a Select lost its keys; Print screen on an Epson from an UltraTerm; JSON `null` accepted as a number | `media_source`, `printer_screen_dump`, `ai_control_json`; the others none |
| A session with a huge clock froze the machine (IWM catch-up) | `iwm_device` |
| `--ii-plus`, and a ][+ ROM alone, ran a 65C02; a saved //e Enhanced started with a ][+'s cards | none: the window's constructor |
| A profile switch out of a loaded session emptied the user's startup disks; a firmware toggle in one swapped its cards | `profile_switch` (the first) |
| `--fujinet` on the default cards went in slot 3, which a //e cannot start from; start-up flags after `--session-load` were lost; `--load` stored cc65's wrapper | `cli_kiosk`, `session_machine`; the first none |
| TransWarp: a paddle that had timed out charged again; the beam lost up to 3.5 % | `transwarp_chunk_sampling` |
| CP/M: `pom2_cpm put` on a full disk destroyed the image; a password set under CP/M Plus made the disk unreadable; a host folder emptied the guest file of its name (four tools); BDOS calls that never happened in the SoftCard II's trace | `cpm_disk_fs`, `disk_tools_smoke`; the first and the last none |
| Z80: an interrupt taken right after `LD A,I` or `LD A,R` zeroes the P/V they read ([B] Zilog) | `z80_core` |
| Z80: five bus stamps off by one to six T-states | none |
| ADTPro: POM2 gave up on its own long cassette packets and on 15 s of silence; a ProDOS-order `.dsk` was sent scrambled; two servers' batches overwrote each other; a lost last ACK; 300 baud on macOS and Linux; Stop on Windows | `adt_engine`; cassette, 300 baud and Windows none |
| A FLAC or MP3 tape with one channel inverted was refused | none |
| Debugger: an unarmed Step ran through an interrupt's entry; VICE labels were refused; the interrupt load stuck at 100 % | `debugger`, `interrupt_load` |
| Recording: a cancelled paste was not recorded | `input_recording` |
| Beam Inspector one byte off at TEXT, MIXED, ALTCHAR and AN3 switches | `beam_view` |
| Card Monitor on Apple video kept the VidHD's text colours and border | `vidhd_card` |
| Round two: AltGr typed the key's base character and pressed fire, in a browser on Linux and Windows | `wasm_links_smoke.mjs` (CI's browser job; events synthesised in Chrome, not a real Windows) |
| Browser: the mouse capture was cancelled at once; a refused one left the menus dead and "POM2 failed" on the page | none |
| Browser: a first visit shorter than 5 s left the screen undocked on every later one | none |
| Kiosk: RESTART booted the floppy drive for a hard-disk game; a character set that does not fit the machine | none: window code |

## Round two's browser fixes, run in Chrome

The deployed page, headless: the right Alt as Solid-Apple (macOS), the
keyboard joystick after Alt-Tab, a disk dropped on a drive picture, a dropped
disk left out of a copied link, a blocked Gamepad API and one failed save all
behave. The pointer given back by Esc works once a capture holds, which needed
the fix above.

## Left open

- **A machine with no character ROM of its own keeps the last one's** after a
  switch (in the browser, the unenhanced //e shows MouseText). Clearing it would
  show the built-in font there.
- **Seeking the AY Keyboard's tune to its very end stops it** even when it
  loops; `ay_keys` pins that.
- **A Chat Mauve mode re-clocked between two frames** shows one UI frame early.
- **An ACK interrupt of the printer** reaches an ALS CP/M card up to 4096 cycles
  late.
- **Left-drag orbit in the 3D view also fires** (round two's point, still the
  owner's).

## What is not known

- Which Linux file systems lack both an exclusive rename and hard links; they
  take the same path as exFAT on macOS.
- How long a real drive takes over 40 bad blocks (ADTPro's silence).
- Whether an NMI, like an interrupt, zeroes the P/V that `LD A,I` reads.
- An NMI that arrives inside a `BRK` takes its vector on an NMOS 6502. POM2
  serves it after the `BRK`: a card's NMI has no cycle inside the instruction
  here, and which of the seven decide is [D] only.

## Not covered

Two POM2 processes on one image; a really full disk; `M6502_Undoc.cpp`,
`CassetteDeck_ImGui`, `UserLayouts`; the drawing half of the heatmap and of the
Disk Inspector. Windows paths were read, not run.

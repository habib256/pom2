# POM2 — Changelog

Notable changes, ordered most recent to oldest. The `git log` remains the
canonical source for the exact mechanics; this file captures the **"why"**
and the pitfalls we don't want to rediscover. Active backlog → `TODO.md`.
Current implementation → `DEV.md`.

Each release has a marker line just above its newest entry; entries above
the newest marker are not in a tagged release yet. A version's notes go in
`docs/releases/v<x.y.z>.md` and are written from the entries between its
marker and the previous one.

## 2027-01-02 — Disk activity, controls and Linux updates

- Disk Inspector lights sector transfers over the fading head trail.
- The toolbar speaker opens master level, mute and Audio Mixer. Right-click toggles mute.
- Beam Inspector omits colour burst controls and readouts when inapplicable.
- Both Videoterm sockets offer nine additional sets. The ROM catalogue also
  includes two US keyboard encoders for Shift/Ctrl regression tests.
- Each Linux AppImage release variant has its own AppImageUpdate channel.

**v1.3.6 marker** — 2027-01-02. [Desktop notes](docs/releases/v1.3.6.md) and [Libretro notes](docs/releases/libretro-v1.3.6.md).

## 2027-01-01 — Paint, debugging and file handling

- Paint preserves a fitted character through video mode changes, keeps DHGR sprite placements
  separate in history and remembers the last successful save name after cancellation or failure.
- Debugger regression tests cover relocated listings, bank selection, breakpoint input and beam
  markers at frame boundaries. A replaced disk image must settle again after a temporary removal.
- Further fixes cover document previews, ProDOS folder updates, recordings, archive names and
  Libretro playlists. The [audit index](docs/README.md) links the reproductions and test runs.

## 2027-01-01 — TransWarp and Zip Chip: the boards' own timing

- **The TransWarp runs at 3.31x, not 3.5x, and pays for the Apple's bus.** Its RAM refresh takes one 1 MHz cycle in 16;
  each access to `$C000-$CFFF` or write to screen memory takes one too, as Apple Assembly Line states (1986), after a wait
  for it to begin, which the speeds of a real card show. The eight loops of SpeedTest timed on a real card come within 3 %: text writes 1.76x for a real
  1.72x, where POM2 gave 3.5x. The cost goes into the instruction's own length, so the beam and every card see it.
- **Zip Chip: an unlocked access to `$C05A-$C05F` from cached code no longer moves the annunciators or double hi-res**
  (manual p. 24). The first pass of the code still does, and the //c Plus is left as it was.
- **A Mockingboard timer no longer drifts against the picture** when a TransWarp or a Zip slows down often (a game that
  reads a paddle each frame: 33 lines in 3000 frames). `SlotBusClock` dropped part of a tick at each slow-down.
- **Older files.** A session or state from 1.3.5 loads and goes on at the new speed; an input recording (`.pom2rec`) made
  there with a TransWarp stops where its timing parts from the recording. 1.3.5 refuses a session saved with a TransWarp
  fitted, or with a Zip Chip whose program left it unlocked and used its registers from the cache.
- Pitfalls: `executeOpcode` set the cycle count after the fetch, and lost what the fetch itself was charged; a snapshot
  record that changes size by one byte makes the rewind ring eight times larger. Found by twenty review passes. Pinned by
  `transwarp_card`, `zip_chip`.

## 2027-01-01 — First launch: the points left open

- **No GPU (virtual machine, remote desktop): the window froze at the first picture**, 12 s on a Windows runner, and
  Windows called it "not responding". The CRT glass shader carried four copies of its resampling loop for the sharpness
  knob, neutral by default. That part, the cable bandwidth and the glow are built when used: 2 s, no freeze. The log
  says how long each first use took.
- **The command line's actions wait for the ROM.** `--load`, `--run`, `--paste`, `--mount`, `--prodos-folder`, `--tape`
  and `--35-disk1` given with no ROM went to an empty machine and were lost. With `--ai-control` and its server up, nothing waits: the
  client may bring its own program. Pinned by `rom_fetch` (wiring) and the Windows launch test.
- **MAME's `apple2p.zip` imports**, its six chips assembled; a merged `apple2.zip` too, the original ][ included.
  Pinned by `rom_import`.
- **winget's "malware" refusal of the v1.3.5 ZIP explained**: its check of the ZIP's structure refuses backslashes in
  names, which the packaging no longer writes. The same check accepts a ZIP built since.

## 2027-01-01 — First launch, second round; RetroBIOS moved on

- **RetroBIOS serves every dump again.** Its PR #90 (merged 2026-12-30) corrected `apple2p.rom` and added the SSI-263A
  and UniDisk 3.5 ROMs, which POM2 had from archive.org alone. The pin is that merge now (`RomFetch.h`), and the whole
  catalogue was downloaded from each source alone. Pitfall: it had dropped `DiskII/boot-16.rom`, a duplicate; the same
  bytes are `disk2-16boot.rom`.
- **Any machine's ROM starts that machine.** A user whose one dump was an original ][, a 1983 //e or a //c Plus kept an
  empty screen, at the drop and at every restart. Pinned by `system_profile_smoke`.
- **Download starts the machine when the ROMs were there already**, copied by hand or fetched by another window.
  Pinned by `rom_fetch`.
- **The empty screen and Welcome named a ][+ and its files** while a //e was to start; `--preset` could end on a ][+.
- **Kiosk with no ROM**: Enter or the gamepad's A downloads the ROMs; it took a mouse. The waiting disk is named there.
- **macOS: a disk opened from the Finder with no ROM** said "was not inserted" over the offer, though it was waiting.
  Files can be dropped while the offer is open.
- **The download says what happened.** A cancel reported archive.org as down and RetroBIOS as used; a full disk blamed
  archive.org; a network that drops packets took forty minutes to fail. The //e's ROM comes first, so a run cut short
  starts that machine. Pinned by `rom_fetch_archive_down`.
- **A wrong dump in a folder searched later is left alone.** It was replaced there, perhaps in another program's folder,
  and the folder asked for got nothing. An import says when it replaced a file, and why it could not read one.
  Pinned by `rom_fetch` and `rom_import`.
- **The Windows ZIP had CRLF text files**, so `bundled_disks/SHA256SUMS.txt` checked nothing. `.gitattributes` keeps
  every file as committed. `tools/check_zip_paths.py` is stricter and has a self-test (`zip_paths_check`); the tarball
  and the .deb are checked against the manifest; the release fails if it cannot read `POM2.exe`'s imports.
- **Guide**: an invalid ROM is skipped, not refused; the browser has no ][+; where the ROMs are when a ZIP is updated.

## 2027-01-01 — CI: the macOS tests run again

- **The macOS job stopped before its tests.** `libretro_batocera_install` is registered on Linux alone, and
  `tools/ctest_registered.txt` required it on macOS too. It carries the `linux` tag now.

## 2026-12-31 — Libretro: the CRT shaders on Batocera

- **Batocera showed the bare picture.** It starts RetroArch with `--set-shader` (its general default,
  `sharp-bilinear-simple`), which wins over the core preset `presets/POM2/POM2.slangp`. The presets are now four Batocera
  shader sets, `pom2-crt` the Apple II default, declared by `libretro/batocera/boot-custom.sh`, which the Linux ZIPs carry.
  Pinned by `libretro_batocera_install`. Pitfall: a set chosen in EmulationStation still wins over that default.

## 2026-12-31 — Windows: the first launch keeps the disk, the ZIP's paths

The published v1.3.5 ZIP, driven on GitHub's Windows runners.

- **A disk opened before the ROMs are installed now boots once they are.** A new user who double-clicked a disk was
  offered the ROMs, and the machine then started without it: only the log said so. The last disk asked for waits
  (`DiskWaitingForRom`, `RomOfferText.h`), is named on the empty screen, and boots however the ROM arrives: download,
  import, Reload ROM, Machine ▸ Profile. The Disk Library's insert + boot waits too. A session loaded meanwhile
  drops it, and so does **Do not start this disk** on the empty screen. Welcome closes when it boots: it covered the
  screen. The holder and its wiring are pinned by `rom_fetch`; the boot itself was seen on the real window.
- **A ROM dropped or imported starts a machine that had none**, as a download did. Dropped together with a disk, it is
  installed first; it used to be skipped. The download offer, if open, goes: it stood over the machine, its count stale.
- **A disk named at launch that does not boot says why in a dialog**, not only in the log.
- **The Windows ZIP stores `/`, not `\`** ([B] PKWARE APPNOTE 6.3.10 § 4.4.17.1): PowerShell 5.1's `Compress-Archive`
  wrote 220 of its 226 names with backslashes. CMake's archiver makes it now, and the release refuses a malformed one
  (`tools/check_zip_paths.py`). [F] winget's archive scan refuses the v1.3.5 ZIP and Microsoft Defender finds nothing
  in it; whether the backslashes are the reason is not known. A winget install of a new ZIP would settle it.
- **`package_windows_release.bat` works from its own folder**: run from another, it deleted that folder's
  `dist\POM2-Windows`.
- **ROMs downloaded by a Scoop install go to the per-user folder**: an uninstall deletes Scoop's own.
  Pinned by `rom_fetch`.

## 2026-12-31 — Debugger: disassemble from here, the banks written, code in any bank

- **A line stuck as `.BYTE`.** Go to an address inside an instruction drew the byte above it as data, and the listing
  kept that line for good: neither the wheel nor an instruction assembled there brought it back. A right click now has
  **Disassemble from here**, remembered for the session; an instruction assembled in the Debugger is listed as one
  there, and Go to such a line reads it again.
  Pinned by `disasm_navigation` and, for the menu and what is remembered, `memory_viewer_write_lock`. Pitfall: `DisasmWalk` never re-checks a line kept as data (a scroll must come back to
  the same lines), so whoever knows better has to say so (`disassembleAt`).
- **The Memory row names the bank read and the bank written** (`RAM R main W aux0`), the language card too. `$0400` and
  `$2000` appear only when 80STORE sends the display pages elsewhere. Pinned by `debugger`.
- **Memory Viewer: Main or Aux, LC1 or LC2, and ALTZP in one click**, in Hex and in Code, combined as the machine's
  switches are. The code view used to show the CPU's mapping only; the banks chosen now stand over it, each line naming
  its own. Pinned by `memory_viewer_policy` and
  `memory_viewer_write_lock`. A viewer saved in Code while a bank was chosen in Hex now opens on that bank.
- **Going up to a known instruction.** The guess that shows a table's first bytes as data could swallow a known start
  (the PC's, a breakpoint's) just before the table, a lone `RTS` for instance. Pinned by `disasm_navigation`.

## 2026-12-31 — Two POM2 windows no longer undo each other's settings

- A save wrote this window's whole store over `state.cfg`: the last window closed put back every setting changed in the
  others. `Settings::save()` now reads the file again, one window at a time (`MediaCommitLock`), and writes only the
  keys changed here since the last load or save. An edit made by hand while POM2 runs is kept too. Pinned by
  `settings_roundtrip`.
- Pitfall: a key absent when a window started and set since counts as changed there. When two windows change one key,
  the last save wins. The panel layout (`imgui.ini`) is still written whole.

## 2026-12-31 — 80 columns start 7 dots left of 40

- On a //e the 80-column and double-res picture starts 7 dots of 14M before the 40-column one ([A] Accurapple's
  logic-analyser captures, [B] Sather, *Understanding the Apple IIe*, p. 8-26). POM2 drew both from the same x. A frame
  that shows both (HGR or GR MIXED over 80-column text, a mode change between two lines) is now 567 dots wide, each
  line in its place. The dots themselves are unchanged, and so is every other frame.
- The RGB cards too: a photo of a real //e shows the text left of the picture on the composite and on the RGB screen
  ([A], MAME issue #10759). Le Chat Mauve is taken as the Video-7 of the photo ([F]). A //c is taken as a //e ([E], the
  "Apple II Fonts" page names it).
- In the window the 40-column picture keeps its place and scale, the 7 dots go in the free space on its left, and the
  mouse still lands on the dot under the pointer (`ScreenLead.h`). Without that space, or under the monitor artwork,
  the frame is drawn 1.2 % narrower, the mouse still right.
- Pitfall: the SDK and the libretro core can now hand over a third width. Not shifted, [F]: a frame with a line split
  between the two, a VidHD.

**v1.3.5 marker** — 2026-12-30. Release notes: [v1.3.5](docs/releases/v1.3.5.md). Libretro core released with it: [libretro-v1.3.5](docs/releases/libretro-v1.3.5.md).

## 2026-12-30 — Eighth round: wide WOZ tracks, protected hard disks, F12 and the tape

[The round](docs/audits/bug-hunt-2026-12-30-round8.md): sources, what stays open, what is unknown.

- **The hard disk card's STATUS says a medium is protected** (`$2B`): without it ProDOS leaves files
  open. The SmartPort card keeps the Liron's silence.
- WOZ: separate tracks sharing one record mount read-only. Pitfall: one wide track may cover five
  quarter tracks (The Bilestoad), and CiderPress II also puts track 0 in the last map entry (159),
  which no head reaches: the first versions of the rule called both damage.
- F12 no longer puts an edge in a tape being recorded: only power-on clears the output.
- Built-in network: a guest that refuses the window probe gets its stream back at once.
- E-Z Color: the lines before a register store are scanned with the registers of before it.
- A CFFA session keeps its settings key; a rewind clears the SCSI card's bad block.
- A zip made to be slow is given up at once; a guest file whose host name is taken by another
  entry gets a suffix instead of going to `.pom2-conflicts/`.
- **A guest directory with the name of a host file** goes to `NOTES.1`; it made every save of the
  folder fail. A `.dsk` in ProDOS order reformatted as Apple Pascal is read back in its own order.
- Undocumented NOPs read their operand; a Diablo 630 page holds its last half line.

## 2026-12-30 — Seventh round: flux captures safe, programs from $4001, drive sounds

[The round](docs/audits/bug-hunt-2026-12-30-round7.md): sources, what stays open, what is unknown.

- **A flux WOZ whose map is lost or misplaced is no longer mounted blank and writable**: a format
  would have been saved over the capture. `pom2_disk recover` keeps a last track that only lacks
  its padding, and refuses a file whose FLUX map is gone.
- **An Applesoft program saved from `$4001` lists under ProDOS**: its address is read in its line
  links, which BASIC.SYSTEM moves by load address minus aux.
- **Two defects of the sixth round**: the ImageWriter I cut a wide picture on narrow paper, and
  `AT&C1` from Applesoft left carrier on. Pitfall: Applesoft ends the line with `$8D`.
- No more silence between a drive's start and its whirr, and a muted drive forgets its old sounds.
- Epson forms hold their last line (`ESC N 12` leaves 54). Pitfall: 11 - 12/6 - 1/6 is not exact.
- The ImageWriter I's odd commands (`CTRL-H`, bad digits, `ESC s`, `GS`) follow its ROM.

## 2026-12-30 — Sixth round: a modem that dials, 3.5" writes that stop, the ImageWriter I's own ROM

[The round](docs/audits/bug-hunt-2026-12-30-round6.md): sources, what stays open, what is unknown.

- **A name blocked in the host's hosts file is blocked for the guest again**: the fifth round asked
  the DNS server behind its back.
- **`PR#2` works with the Hayes modem and Apple's ROM**: carrier is on from the start (`&C0`, the
  factory profile), so a number can be dialled. `AT&C1` still makes it follow the call.
- A 3.5" write stops at its underrun instead of erasing until the next access, and the read
  windows are the IWM specification's to the clock.
- The Sound/Speech I's S, F and SH are filtered as on the chip: less low hiss. Pitfall: MAME's
  coefficients had two terms swapped, and a factor of 10,000 hid the lost level.
- **The ImageWriter I follows its own ROM**: custom characters, long graphics lines, margins, tabs,
  five proportional widths.
- A stopped SCSI disk is not ready; the ROM's RESERVE, RELEASE and diagnostic calls are answered.
- The Applicard's boot ROM runs at its real pace, with four wait states a memory cycle.
- Without the Super Serial Card's ROM, `$Cn07` prints and `$Cn05` reads, as the manual says.

## 2026-12-30 — Fifth round: AppleTalk calls that end, speech pitch, CP/M passwords

[The round](docs/audits/bug-hunt-2026-12-30-round5.md): sources, what stays open, what is unknown.

- **The Workstation Card interrupts the Apple II**: an asynchronous AppleTalk call now ends.
- The formant voice sings above 400 Hz and glides in the transitioned mode.
- The loopback fence of the built-in network sees the IPv4 address inside NAT64 and 6to4 ones.
- CP/M Plus: a file's password is renamed and deleted with it, and a new file starts without dates.
- `ATZ` answers before it resets, so `ATQ1` keeps it silent, as the manual says.
- A paddle's pulse starts at the access, a UDP SEND is cut at 1472 bytes, an even slot shows
  the Videoterm's other page.
- Pitfall: a Sony drive hears the SuperDrive card only while Setup bit 1 is set.
- Network down is no longer "no such name" to the guest: when the host finds no address, the
  DNS server is asked and its own answer passed on.
- The Enhanced German character set is Apple's own, rebuilt from two dumps to the checksum of
  342-0275-A. The Videoterm draws 8-dot cells when a program asks for them.

## 2026-12-30 — Fourth round: CFFA settings, card conflicts, a real NEC printout

[The round](docs/audits/bug-hunt-2026-12-30-round4.md): sources, what stays open, what is unknown.

- **What the CFFA's own menu saves is kept**, in the settings (`cffa_slot<N>_eeprom_...`); `roms/`
  is never written. It was lost at every slot change.
- Two cards selected on `$C800`: five cards follow the rank measured on a real II+.
- The No-Slot Clock counts hundredths. Pitfall: the second and its hundredths come from two
  calls, so a pair that straddles a second is read again.
- A `BRA` and the 65C02's extra decimal cycle make their dropped reads.
- A tone of narrow speaker pulses is as loud in either polarity.
- FujiNet `N:` checks Content-Length: a cut page is an error, a page on an open line comes at once.
- The 8510A and the NEC obey their own manuals; the NEC follows the printout in its manual.
- The Hayes modem accepts ordinary initialisation strings, and `A/` repeats a command.
- The MusicSystem sounds at x12 to x16.

## 2026-12-30 — Third round: //c Plus self-test, disks without the P6, grades

[The round](docs/audits/bug-hunt-2026-12-30-round3.md): sources, what stays open, what is unknown.

- **The //c Plus fails its own ROM test no more**: `$CC00-$CDFF` reads its ROM. MAME answers
  the floating bus there, and POM2 had copied it.
- Without Apple's P6, `$C08D` restarts POM2's own sequencer, as copy protections expect.
- **Two fixes of the second round were wrong** and are redone: a session saved inside a block
  write could be refused whole, and a telnet key could eat a letter of a paste.
- `IN#2` no longer runs again what telnet typed before it.
- An AY-3-8910 or 8912 with no register selected reads `$00`; a Z80 push writes its high byte first.
- Disk Commander: DOS 3.3 catalogs end on track 0, both DiskCopy tag sums are taken, and a
  resource fork left out is mentioned.
- The //c Plus ROM's own 5.25" block write works: the IWM now times nibbles in its asynchronous
  mode. Pitfall: this card also shadows the 3.5" traffic, so with nothing turning it must
  answer "ready" and "not in a write", or a //c Plus hangs at `$C8A6` and a //c at `$C9B2`.
- A clock set by a program ignores the host's daylight-saving change (new `CLK2` and No-Slot
  Clock v4 records, written only for a set clock).
- The 8910's tones start high, a Z80 RESET keeps its registers, a renamed ProDOS file loses the
  old lower-case bits, and directories above a change are dated.
- Some twenty grades corrected from primary documents, films and captures; two went down.

## 2026-12-30 — Second round: disks, copies, serial, printers

[The round](docs/audits/bug-hunt-2026-12-30-round2.md): sources, what stays open, what is unknown.

- **A reset inside a ProDOS hard disk write left half a block on the user's disk.**
  The card now hands the medium whole blocks. A session saved inside a block write has
  a new record, `HDV3`.
- **Disk Commander** keeps the holes of a sparse file, gives files from a Zip, 7z or
  gzip normal access and Apple line ends, and no longer rejects sound DOS 3.3 copies.
- CFFA: a 32 MB image is no longer announced as 0 blocks.
- FujiNet, Uthernet II: bounded reads, a clean close, small raw rings served.
- Super Serial: a telnet key is typed once after `IN#2`. Pitfall: the card gives a
  program 4096 cycles to take the byte before the keyboard gets it.
- Printers: the carriage returns on the character that does not fit, not on the
  last that does; each Epson obeys its own codes.
- Phasor in Echo+ mode has its left speaker whole. ThunderClock's TEST gives 32 Hz.
- **The 65C02's dropped reads were mostly untested**, against what the first round
  said. Each has a test, and `BBR`/`BBS` make theirs.
- AppleColor: colour bandwidth from Apple's 3.0 MHz, so a sharper picture. A track
  added to a WOZ is visible from its quarter-track neighbours.

## 2026-12-30 — Ten passes against the documents

[The hunt](docs/audits/bug-hunt-2026-12-30.md): sources, what was declined, what was not read.

- **A sector saved to a WOZ could be unreadable** when the track's bit cell is not
  32: transitions were placed on the track's grid, where the controller counts
  cells on its own clock. A flush in the middle of a write also left an old bit
  behind, at any width. Both are in 1.3.4. Pitfall: a test that writes one
  transition sees neither.
- **A CP/M disk could be opened, and written, in the wrong sector order** when its
  first file began with 128 zeros. The disk is now ambiguous and refused, and
  Disk Commander refuses an edit that would make it so. 1.3.4's `pom2_cpm` has the
  defect.
- Krunch leaves Pascal `.BAD` files on their blocks.
- **The 65C02 makes its discarded reads on the bus**, like the NMOS part: the RTS
  trick into `$C100` touches `$C0FF` on an enhanced //e too.
- **Z8530**: six corrections to interrupts, latches and the reset value of WR14,
  from Zilog's 1986 and 1992 manuals. One undoes a change of the day before.
  Pitfall: the external/status latch closes with interrupts off, so a driver
  sends Reset Ext/Status twice before enabling them, as Zilog's examples do.
- ProFile: CMD ends a transfer, not a byte count. SuperDrive card: only Mode 0
  rewinds the parameters. UltraTerm: no video RAM above `$CDFF` on reads.
- Some thirty grades raised, two lowered, and the comments and line references
  that went with them.

## 2026-12-29 — Unstable tests, three bugs behind them, dead code

- **A stopped FujiNet could leave a process behind**, holding its port: one
  forked while the kill walked the group missed the signal. The group is swept
  until it is empty and the leader reaped last, so its id cannot be reused
  meanwhile (`ChildProcess.cpp`, Linux and macOS).
- **A save went ahead unlocked, without a word**, when the lock folder had been
  removed by a cleaner. The folder is made again once (`MediaCommitLock`).
- **ADTPro over UDP lost half a request** after a host stall: the stall was
  counted as silence after the bytes that had just arrived. An interval that
  brought bytes is no longer silence (`AdtEngine::take`).
- Tests wait on the condition instead of a fixed time, and take the ports the
  host gives. Pitfall: a paced guest that restarts its deadline at each slice
  adds up every late sleep; carry the debt over (`tests/card_scenarios.py`).
- Code that nothing used, tests included, is gone. Test-only code stays.

## 2026-12-29 — Passport MIDI reception

- The MC6850 checks parity and the first stop bit on sampled input.
  A lost frame leaves the unread character's error flags intact. Saves
  preserve both flags. [Receive checks](docs/audits/sources-research-2026-12-28/decisions.md#passport-receive-parity-and-framing)

## 2026-12-29 — Epson FX-80 nine-pin graphics

- `ESC ^` now prints all nine wires at 60 and 120 dpi. Graphics stop
  at the right margin even when accumulated dot positions fall just
  short of it. [Ten checks against Epson's examples](docs/audits/sources-research-2026-12-28/decisions.md#fx-80-nine-pin-graphics)

## 2026-12-29 — Uthernet I internal loopback

- The CS8900A checks the guest's Ethernet frame check sequence when
  automatic CRC generation is disabled in internal loopback. Drivers
  can now inspect the original erroneous bytes after a session reload.
  [Tests and compatibility](docs/audits/sources-research-2026-12-28/decisions.md#cs8900a-loopback-check-sequence)

## 2026-12-29 — Uthernet II receive capacity

- TCP and UDP can fill the last bytes of a W5100 receive buffer.
  The read command distinguishes a full ring from an empty one across
  pointer wrap and session restore. Older readers reject sessions that
  require the extended counter. [Evidence and tests](docs/audits/sources-research-2026-12-28/decisions.md#w5100-receive-capacity)

## 2026-12-29 — Z8530 asynchronous reception

- Local loopback now respects independent transmit and receive lengths.
  A sampled character can report bad parity on eight data bits and a
  missing stop bit. A pending divider change respects the selected clock
  for the following word. Error Reset releases a pending special interrupt
  when a good byte follows. The disabled transmitter's EOM command now
  reports the interrupt copy described by Zilog.
  [Checks and limits](docs/audits/sources-research-2026-12-28/decisions.md#z8530-asynchronous-reception)

## 2026-12-29 — ThunderClock Plus fallback

- With no EPROM installed, a numeric clock read now returns the string
  length in X. Programs can select 64, 256 or 2,048 Hz through the write
  entry. [Ten firmware checks](docs/audits/sources-research-2026-12-28/decisions.md#thunderclock-plus-firmware)
  compare the 6502 interface with the manuals and Thunderware U9 v1.3.

## 2026-12-29 — E-Z Color sprites

- E-Z Color now processes the first lines of a new frame when a single
  time advance crosses the frame boundary. A status read could miss
  the fifth sprite on those lines. [Ten TI checks](docs/audits/sources-research-2026-12-28/decisions.md#tms9918a-ports-and-sprites)
  cover the ports, interrupts and sprite engine.

## 2026-12-29 — Passport MIDI timers

- Writing a frequency measurement preset now preserves the live MC6840
  counter. Timer 3 also keeps its divide-by-eight phase across very large
  time advances. [Ten timer checks](docs/audits/sources-research-2026-12-28/decisions.md#mc6840-timer-registers)
  cover these cases, shared byte buffers and interrupt acknowledgement.

## 2026-12-29 — A.L.F. register and timing checks

- [Ten checks against TI examples](docs/audits/sources-research-2026-12-28/decisions.md#sn76489-transfers-and-timing)
  cover the SN76489 transfer protocol, divider sweeps, noise rates, output
  levels and the shared latch on the MC1. The audio model is unchanged.

## 2026-12-29 — AY envelope checks

- The shared AY mixer now has tests for all [ten rows of the GI envelope chart](docs/audits/sources-research-2026-12-28/decisions.md#ay-envelope-curves)
  on the 8910 and 8913, plus tone, noise and fixed amplitude checks.
  The rendered sound is unchanged.

## 2026-12-29 — Echo+ speech

- Echo+ drops leftover speech bytes at the end of a phrase and accepts
  commands as soon as the FIFO runs dry. A refill during the final fade
  could restart speech and swallow the next command. The
  [ten TMS5220C checks](docs/audits/sources-research-2026-12-28/decisions.md#echo-and-the-tms5220c)
  also cover rate selection, frame lengths, interrupts and reset.

## 2026-12-29 — Z8530, Uthernet I and CFFA

- The Workstation Card SCC now honours short synchronous words, returns
  local loopback parity and detects parity errors in sampled 5–7 bit
  asynchronous words. Crystal mode clears the async SYNC indication.
  RR2 inspection shows the current vector. [Ten Zilog checks](docs/audits/sources-research-2026-12-28/decisions.md#z8530-ten-checks-against-the-1986-manual)
  document the tested cases.

- The CS8900A internal collision test honours Onecoll. Drivers can read the
  collision count and service receive and transmit counter warnings.
- CFFA reports an invalid track length on ATA command `$91` and blocks
  media access until the guest sets valid geometry or resets the drive.
- [Session compatibility](docs/session-format.md) changes while a counter
  report is pending or the drive has rejected a translation.

## 2026-12-29 — CCS 7710 and Passport MIDI

- The CCS 7710 clears the parity bit on seven-bit receive words.
- Passport MIDI resumes a waiting transmission when BREAK ends. Receive
  overflow becomes visible after the valid byte is read. The [Motorola
  checks](docs/audits/sources-research-2026-12-28/decisions.md#motorola-serial-and-timer-checks-29-december)
  cover the timer and both serial cards.

## 2026-12-28 — 6522 timers, Epson graphics and Ethernet

- The 6522 now reloads the low byte of timer 2 when it clocks the shift
  register. A `$0114` count raises the timer flag after 44 cycles.
  The [VIA checks](docs/audits/sources-research-2026-12-28/decisions.md#6522-shift-clock-and-pb7)
  compare 14,336 port and interrupt reads with six reference files.

- Epson FX and RX graphics modes 2 and 3 skip a pin for one column after
  firing. The printed dots and strike counts follow the selected mode,
  including after a graphics command is reassigned.
- Uthernet I keeps the IAHash enable for each frame through filter changes
  and session restores. Older builds reject a save if a queued unicast
  hash hit needs the new flag. The [hardware notes](docs/audits/sources-research-2026-12-28/decisions.md)
  also cover the Passport ACIA control words and ImageWriter II recordings.
- Uthernet II preserves PTIMER through rewind, session loads and DNS
  setting changes. Only a program that wrote zero to PTIMER needs the
  new session reader. Old sessions used zero for the DNS marker.

## 2026-12-28 — Serial interrupts, Sony speed and Ethernet status

- The 6551 holds DCD and DSR at the first interrupt until STATUS is read.
  A short connection is visible even if the peer disconnects before the
  first poll. [Session compatibility](docs/session-format.md#the-cable-is-unplugged-kinds-42-44-serial-kind-7)
  depends on whether an earlier sample needs saving.
- Sony /TACH now follows the platter through all five zones. The last
  pulse of a revolution no longer absorbs the rounding error of the others.
- Uthernet I reports AUI in automatic mode without a 10BASE-T link.
  The [evidence and tests](docs/audits/sources-research-2026-12-28/decisions.md)
  also distinguish Ctrl-Reset from SmartPort INIT on the Liron.

## 2026-12-28 — IWM drive timing, SSC/Liron overlap and printer data

- Both IWM paths now release the drive at 581 or 1,188,974 stock cycles
  according to LATCH, or immediately with MOTIM. The [rev B bench counts](docs/audits/sources-research-2026-12-28/README.md#drive-enable-after-motor-off)
  explain why an IWM driving a 5.25-inch disk can have a very short delay.
  The original Disk II keeps its 556 timer.
- The Super Serial Card and Liron can drive `$C800` together. The CPU and
  debugger see `20 8A` in either order. Snapshots preserve both enables.
  Other pairs retain the first claimant.
- Epson bit 7 commands now reach graphics bytes and parameters. The Apple
  DMP manual confirms programmable vertical tabs. Tests cover its 66- and
  72-line limits. A separate [ROM comparison](docs/audits/sources-research-2026-12-28/supplement.md)
  keeps delayed mouse motion interrupts pending in both implementations.

## 2026-12-28 — MAX speed no longer freezes the window, 8x, Paint Editor paste and sizes

- **Speed MAX left the window at a few frames a second**, hard even to close. On a host
  that cannot run 1 000 000 cycles a tick the CPU thread never sleeps, and it took the
  machine's lock back before the window's thread got it: 0.1 to 0.6 s for each lock, and
  a frame takes many. The sound was suspected and is not involved: same figures without it. The CPU
  thread now lets a waiting thread in first (`StateMutex.h`). On a Mockingboard demo:
  4-6 frames a second before, 50 after, at the same emulated speed.
- **No sound at MAX.** The sources cannot follow it and played torn pieces. The mixer
  silences the machine (the drives and the printer too), not the AY Keyboard or the SFX
  preview, nor your own mute setting; any other speed brings the sound back.
- **Speed 8x** in the toolbar, the command palette, `/speed` (`4x` and `8x` presets) and
  `pom2_headless --speed`.
- **Paint Editor: a paste replaces what is under it**, black dots included. Blue pasted
  over orange came out white, the orange dots staying lit between the blue ones. HGR
  selections are copied dot for dot: an odd distance turns blue into orange, as a byte
  copy does on the machine. Sprites keep their see-through holes.
- **Paint Editor: Shift draws a square on screen in DHGR and DLGR too**. It counted
  points, two dots wide in DHGR: the square came out twice as wide as high, and half as
  wide in DLGR. Near an edge it shrinks whole instead of being cut on one side.
- **Paint Editor: a Magnifier button** splits the canvas: the page zoomed, where you
  draw, and the whole page beside it (under it in a narrow window). A click on the whole
  page moves the zoomed view, and the bar between them is dragged. Off by default, kept
  from one launch to the next.
- **Paint Editor: the size of what you draw or select** beside the position, and
  **Square** / **Circle** as the tool's name while Shift is held. `col->`, nearly always
  equal to x, is gone; *lights x=* appears when the colour lights a neighbouring dot.

Pinned by `ui_worker_contention`, `audio_mix_law`, `device_clock_fanout`, `hgr_paint_editor`, `pacing_invisible` (x8) and
`ai_control_server_smoke`.

## 2026-12-28 — Disk Commander writes into partitions, repairs DOS disks, makes CP/M and Pascal ones

- **The ProDOS partitions of a hard disk are edited in place**, with undo. The image is
  copied with the change in it and then swapped, so a disk of hundreds of megabytes is
  never left half written. Refused: a disk in a drive, a locked 2IMG, more than 4 GB.
- **DOS 3.3 gets the tools ProDOS had**: recover a deleted file, a map of the sectors, a
  sector viewer, and a repair of the free-sector map on a copy. On the 999 DOS disks of
  a collection, 23 had sectors of a file marked free, which DOS would write over.
- **New image** makes empty CP/M and Apple Pascal disks. A disk of $E5 throughout is
  now recognised as an empty CP/M one, whatever its name.
- **Krunch** puts the free blocks of a Pascal disk in one piece. The panel shows the room
  left on CP/M and Pascal disks.
- **`.7z`** archives open like zips.

Pitfall: two partitions of one image share a path, so "is it the same disk?" is asked of
the path and the place (`CatalogPane::sameVolume`).

- A file a Pascal program named with a character the Filer reserves (*PR#1*) keeps its
  name when it is copied to another Pascal disk, and can be edited.

Pinned by `disk_file_import`, `disk_catalog_media` and the portable
`diskcommander_smoke`. Tried on copies of a MicroDrive/Turbo card's image and of an Apple
CD of 1989 (Apple partition map): a file copied into a partition changed nothing outside
it, undo gave back the same bytes, and ProDOS booted from both volumes and read the file
(the volume alone for the MicroDrive, which POM2 has no card for; the start of the CD,
once PRODOS and BASIC.SYSTEM were copied into it). FocusDrive and CFFA
images were not tried. The CP/M and
Pascal disks were tried under CP/M 2.20 (SoftCard) and Apple Pascal 1.1 in POM2: a disk
edited here and one made anew, both booted, listed, read and written by the guest.

## 2026-12-28 — Disk Commander opens partitioned hard disks, zips and odd disks

- **Hard disks of several volumes**: Apple's partition map (SCSI cards), MicroDrive,
  FocusDrive, and the CFFA's volumes every 32 MB. The disk lists its partitions, and
  each opens in place. Only one is in memory at a time, so a disk may exceed 64 MiB.
  HFS partitions are named, not read.
- **`.zip` and `.gz`** open; one that holds a single disk image is that disk.
- **DOS 3.3 disks with an unusual VTOC** (32 or 40 tracks declared, the sector size's
  bytes swapped, a DOS 3.2 VTOC) were refused: 45 disks of a collection of 1 699.
- **Images a few bytes short or long** open, as does the sound half of a **hybrid disk**
  whose other catalog is damaged.
- All of these are read only, and an amber line says why.

Pinned by `disk_catalog_media` and the portable `diskcommander_smoke`. The partition
layouts come from CiderPress II's notes; no image written by a real card was tried.

## 2026-12-28 — Disk Commander writes on CP/M and Pascal disks

- **Copy, move, rename, edit and delete in place** on CP/M and Apple Pascal images,
  with undo. Until now only a separate copy of the disk could be made.
- Text files are converted to the target's own text, both ways; other files are
  stored byte for byte. CP/M names are cut to 8.3, shown before the copy.
- A CP/M file changes user area by renaming it: `4/NOTE.TXT`.
- Refused: a disk whose sector order is uncertain, a Pascal directory with a damaged
  entry, a read-only CP/M file, the last file of a CP/M disk.
- `pom2_cpm rm` given a name in the disk's own mixed case now deletes that file, not
  its upper-case namesake.

Pinned by `disk_file_import`, `disk_archive`, `cpm_disk_fs` and the portable
`diskcommander_smoke`.

## 2026-12-28 — MB1, Electric Duet and TurboSound music

- The AY Keyboard, and **Play in AY Keyboard** in Disk Commander, take **MB1** and
  **Electric Duet** songs. The 47 songs of two Electric Duet disks are recognised.
- **PT3 TurboSound** modules play their six voices on two chips; only the first
  three were heard.

Pinned by `ay_keys` and `disk_archive`.

## 2026-12-28 — Disk Commander reads every kind of disk medium POM2 mounts

- **3.5-inch captures**: WOZ and MOOF, 400K, 800K and 1.44M, through the drive's
  own decoder. Of the 588 such WOZ of the woz-a-day collection, 556 open; all
  were refused before.
- **A2R** captures of 5.25-inch disks and Trackstar **`.app`** dumps.
- A disk with no catalog POM2 knows (*DIX*, a game that loads itself by sector) is
  still refused, and the message says why.
- A track stored as flux lost sectors when the disk was written a little slow or
  fast: it was cut at a fixed rate instead of at its transitions.
- GS/OS files with two forks were listed as readable and failed when opened; they
  now say why they cannot be read.

Pinned by `disk_catalog_media`.

## 2026-12-28 — Disk Commander reads far more WOZ and nibble images

- **A disk was refused for one sector lost by POM2 itself.** Reading a WOZ, the
  Commander cut each track at its first FF FF, taking it for sync; sector data
  holds that pair too, and the sector it fell in was lost. *Apple Pascal 1.1* and
  *Battle Chess* now open.
- **Altered sector marks** (16 and 13 sectors) and **disks with their own
  nibble table** (*Bolo*, *Gertrude's Puzzles*) are read, checksums verified.
- **A disk with unreadable sectors** opens if its catalog is whole. The files
  that need one of those sectors are listed as unreadable.
- **SSG's games** (*Reach for the Stars*, *Carriers at War*) and **Nibbles Away II's
  disks** have ten sectors a track and no catalog: refused, their format named.
- The Disk Inspector names these sectors too, in orange.

Of 2 245 original 5.25-inch disks (woz-a-day), 1 481 now open, against 372, and
none that opened before is lost (`disk_catalog_formats`, `disk_format_map`).

## 2026-12-28 — Disk Inspector: Broderbund's RW18 format

Hovering an RW18 track (*Prince of Persia*, *Airheart*, *Tetris*...) now names
each field with its track and sector, where it said "not a DOS 3.3 field". The
format stays orange, since DOS 3.3 cannot read it; a sector whose checksum fails
is red. Checked on nine original disks, 1 817 sectors (`disk_format_map`).

## 2026-12-28 — Mountain Computer MusicSystem

The sixteen-voice digital synthesizer of 1980, two cards in two consecutive
slots: in Slot Configuration, card 1, then card 2 in the next slot.

- Its own Music Player finds it and plays its songs in stereo.
- The Apple runs at half speed while it plays, as the card's manual says: the
  card takes every other memory cycle.
- No light pen. The alphaSyntauri software starts, but its music keyboard is a
  separate card that POM2 does not have.
- Written from the manual where MAME differs: left and right, the start
  sequence, the half speed (DEV § Mountain Computer MusicSystem).
- A session saved with it needs this version or later.

## 2026-12-28 — Breakpoints follow their labels across a restart

Asked by a user: addresses move at nearly every build, so a breakpoint
kept at its old one stopped between an opcode and its operand, or
never.

- **Restart when a disk is rebuilt** reads the symbol files again and moves each
  breakpoint (BP, BPMR, BPMW, ranges) to its label's new address, conditions
  included. Those without a label, or whose label is gone, are removed.
  Hardware addresses stay. Without symbols, or if a file cannot be read, nothing
  changes (`SymbolStops.h`, `debugger_edits`).
- The label is noted when the breakpoint is set, not at the restart: *Reload
  changed files* may have replaced the old build's labels by then.
- **Restart button** left of the power-cycle, with View → Advanced tools: the
  same restart at will. It takes the disks that changed since they were mounted.

## 2026-12-25 — A seventh round: more primary sources

Ten passes on what the sixth had not reached. Report:
[docs/audits/bug-hunt-2026-12-25-round-7.md](docs/audits/bug-hunt-2026-12-25-round-7.md).

- **Speaker**: on a ][, ][+ and //e, isolated `$C030` accesses click one time in
  two, as measured on a real //e. Tones do not change; nor does the //c. A saved
  SDK state can be 16 bytes longer; an older POM2 refuses it.
- **ProFile**: a second PR#7 or boot works; it always failed.
- **SCSI**: the card's registers answer as wired; more than two ID bits select
  no drive.
- **UniDisk 3.5**: the drive's own clock, and its memory survives a bus reset.
- **SoftCard**: a Z80 access can reach a soft switch twice, as its schematic
  implies.
- **Saturn 128K**: Ctrl-Reset no longer resets the card. It can hang there, as on
  the real one; F12 recovers.
- **SNES MAX, 4play**: buttons A and B are the right ones in the designer's Mario
  Bros; the 4play answers over its whole page.
- **Uthernet**: event registers as in the data sheet.
- **Printers**: forms counted in lines, slower paper feed and the right power-on
  switches on the ImageWriter I, the DMP, the 8510A and the NEC.
- **Printers, commands**: `ESC K 2` on an ImageWriter I or a DMP now prints the 2,
  as their manuals say. The DMP has its foreign letters and ignores `ESC T00`. An
  Epson prints italics for codes 160-254 when a Grappler lets bit 7 through
  (`CTRL-I H`), and obeys `ESC >`, `ESC =` and `ESC #`.
- **National keyboards**: with a French, Canadian, German or British character
  set, `é`, `ß` or `£` reach the Apple, typed or pasted. American sets do not
  change.
- **TransWarp**: the card runs at 1 MHz for half a second after an access to a
  slot set to slow, as on the board; it was 20 µs. Disk access is therefore not
  accelerated unless its slot switch says so.
- **UniDisk 3.5**: the drive does not answer the Reset call, as Apple documents;
  a program that sends it waits until Ctrl-Reset.
- **Uthernet II**: a disconnect with no connection is ignored.
- **//c mouse**: reading its flags no longer drops the interrupt.
- **DOS 3.3 disks**: the file list stops where DOS stops. Files behind that mark
  stay on the disk, untouched.

## 2026-12-25 — Video-7: plain hi-res follows MAME's rule

- **The Video-7 RGB card draws plain hi-res with MAME's rule**, no longer the
  Féline's: a lone dot is about twice as wide, as on a film of a real card, and
  runs of dots take one colour. Its other modes, and the four other RGB cards, do
  not change. [D] MAME `hgr_update` @ mame0289; the film fits it better but does
  not prove it dot by dot ([plan § 3.1.2](docs/chatmauve_plan.md),
  `video7_parity_smoke`).

**v1.3.4 marker** — 2026-12-25. Release notes: [v1.3.4](docs/releases/v1.3.4.md). Libretro core released with it: [libretro-v1.3.4](docs/releases/libretro-v1.3.4.md).

## 2026-12-25 — A sixth round: primary sources from the net

Twenty passes looking for data sheets, schematics, photos and measurements of
real hardware. Report:
[docs/audits/bug-hunt-2026-12-25-sources.md](docs/audits/bug-hunt-2026-12-25-sources.md).

- **Workstation Card**: an AppleTalk call now carries its parameters and its
  result. The host's window on the card's memory is paged; it was fixed.
- **Disks**: 3.5" tracks have Apple's own cell time and sector length; a blank
  5.25" track gives noise, so DOS reports it one second later.
- **CFFA**: the device control register is connected, and a soft reset holds the
  drive busy.
- **E-Z Color**: the frame interrupt comes one line later, as measured on the
  same chip.
- **TransWarp**: its processor is a Rockwell 65C02, bit instructions included.
- **Sound and speech**: a shortened AY-3-8910 tone, the duration of an SSI 263
  phoneme after a CTL pulse, the live pitch of the SC-01, the MIDI card's clock.
- **Printers**: line spacing above 127 on the FX-80, graphics length and scripts
  on the MX-80 and RX-80, shadow print on the LaserWriter.
- **RVB Graph**: the colours where bit 7 changes between two bytes.
- **Le Chat Mauve Féline**: its sixteen colours are computed from the resistors
  seen on its board. Pictures converted or previewed for an RGB card take the
  same ones. The Eve, the //c adapter and the Video-7 do not change.
- **ADTPro**: a damaged packet no longer makes the serial or cassette client
  send too much. The serial client sends it again; the cassette copy stops with a
  message.
- **DAN ][, UltraTerm**: the control word reads back; the ROM window is released
  by `$CFE0-$CFFF`.
- **Restart when a disk is rebuilt**: after a session is loaded, the slot booted
  before it is forgotten.

## 2026-12-25 — Ungraded claims: the ones that name a source, and four chips corrected

1127 comments that named a source without a grade were checked against it: 711
graded, 95 wrong and corrected. Report:
`docs/audits/provenance-named-sources-2026-12-25.md`; the count is now
repeatable (`tools/ungraded_claims.py`). Where the source contradicted the code,
the code follows the document, not MAME:

- **Super Serial Card**: when the 4 KB receive queue is full, the bytes that
  arrive are lost and the queued ones kept, as the manual says of the 6551. The
  oldest used to go.
- **SCC (Workstation Card)**: reading the empty receive FIFO gives the last
  character again, not 0; a parity bit asked for in SDLC takes its bit time.
- **NCR 5380 (Apple SCSI card)**: in a send, ACK and DRQ stay up after the last
  byte until the next DACK or the end of DMA mode, so the target cannot change
  phase before. ACK used to fall at once. In a receive, ACK now answers REQ
  before DACK, so a transfer stopped half-way has spent the byte it holds, and a
  send needs ASSERT DATA BUS. A loss of BSY under MONITOR BUSY now
  also resets ICR bits 0-5 and DMA MODE, and DMA MODE cannot be set without BSY.
- **68705P3 (mouse card)**: TCR bit 3 no longer clears the prescaler on a part
  whose timer is set by its option byte. No effect on the mouse card itself.

## 2026-12-25 — Restart when a disk is rebuilt

For a developer who assembles a whole `.dsk` in an editor (GROUiK's way of
working): **File → Restart when a disk is rebuilt**, or `--watch-disks` for one
run. The images in the drives are looked at four times a second; one that
another program rewrote is read again into its own drive and the machine
restarts on it (`RebuiltDiskWatch.h`, `rebuilt_disk_watch`).

- A file counts as finished after a second without a change, so a build made of
  several tools gives one restart; one that is too short is refused and the old
  disk stays.
- It restarts from the slot last booted by hand (`lastBootSlot`), so a data disk
  rebuilt with the program does not take the boot.
- POM2's own saves are told apart by the date and size it recorded for them,
  without reading the file.
- What the guest wrote on the old version goes beside the image, by the rule
  that already covered an image changed under a mount.
- Off by default: a sync client that restores an older copy would otherwise
  restart the machine.

## 2026-12-25 — A fifth round: the documents against the machines

Ten passes on what earlier rounds had not read: the ROM claims ([C]), `DEV.md`
from end to end, the user documents and the claims with no grade. Report:
[docs/audits/bug-hunt-2026-12-25-round-5.md](docs/audits/bug-hunt-2026-12-25-round-5.md).

- **ShrinkIt archives**: an empty file no longer makes the whole archive
  unreadable; a slash inside a file name no longer makes a folder; a "create
  directory" record keeps its path; of two names or two forks, the first counts
  (`disk_archive`).
- **Business BASIC** files that store a length of 0 and no end mark can be
  previewed (`disk_file_preview`).
- **Hard disks**: a save that worked no longer leaves the message of the refusal
  before it (`block512_notch_flush`).
- **E-Z Color on an NTSC machine**: a frame of its VDP lasts the Apple's 17030
  cycles, no longer 17067. Both draw a line in 912 periods of 14.31818 MHz
  (Sather, Table 3.1), and POM2's NTSC clock leaves out the long cycle, which
  the card now adds back. PAL was right (`ezcolor_card`).
- About seventy corrections of comments and documents. The ones that said the
  opposite of the machine: the Grappler+ switch S1:1, the drive that `$CE60`
  selects on a //c Plus, the reset of `$C021` on a VidHD.

## 2026-12-25 — A fourth round, on what the code said it did not know

Ten passes that started from the [D], [E] and [F] notes, the last one against
the day's own corrections. No defect found stops a known program. Report:
[docs/audits/bug-hunt-2026-12-25.md](docs/audits/bug-hunt-2026-12-25.md).

- **65C02 against real chips**: 328 million bus cycles recorded on two NMOS
  6502s, a Rockwell 65C02 and a BBC Master's 65C12, replayed through POM2's core.
  One difference: the discarded read of `JMP (abs,X)` is at PC+2
  (`m6502_undoc_access_timing`). Decimal ADC and SBC agree on all 131,072 cases.
- **E-Z Color**: a data access that comes too soon spoils a few bytes and stays
  in step, as measured on real chips; every byte after it landed one address
  low, which sheared the picture (`ezcolor_card`).
- **][ and ][+ hi-res**: the first dot of a line can come from the byte the
  scanner read just before it, as Sather describes (`hgr_render_smoke`;
  the seven ][+ references of `display_golden_hash` move for this dot only).
- **//c**: with IOUDIS on, `$C058`-`$C05D` switch DHIRES too, by the address
  bits Apple's GLU decodes; bit 7 of `$C070`-`$C077` and `$C068` answer as the
  chips do. The fuse map read carries the //c Plus part name.
- **//c Plus, Zip Chip, FASTChip**: a speaker click or a paddle read no longer
  cuts short the slow period that follows a slot access. The FASTChip runs at the
  stock clock when `$C06A` gets another value while unlocked.
- **3.5" controller (IWM)**: asynchronous writes without the latch bit reach the
  disk, start a whole cell after the load, and the latch-mode motor timer is
  half a millisecond; a write can start while the drive coasts
  (`iwm_device_smoke`).
- **ALS CP/M Card**: the Z80 waits half a clock at each opcode, the least its
  schematic allows (`als_cpm_card`). **Videoterm**: R8 can blank the picture
  (`videx_videoterm_render`).
- **Uthernet I and II**: the indirect-mode bit is required, IP fragments are
  dropped, the CS8900A's test loopback stays off the network
  (`uthernet_cs8900_smoke`, `uthernet2_w5100_smoke`).
- **Serial**: a programmed reset of a 6551 keeps a pending DCD or DSR interrupt
  until the status is read (`ssc_acia_smoke`). The Workstation Card's SCC goes
  back to hunting after each received frame; Zilog's own pages disagree, so this
  one stays [F] (`scc8530_smoke`).
- **RGB cable bandwidth**: the setting follows the dot clock of the picture shown,
  a card's as well as the Apple's (`crt_glass_resample`).
- **Le Chat Mauve Eve**: HR1 and HR2 together without AN3 are black, as the
  manual's table says (`chatmauve_dot_rules`).
- **Sources**: about sixty claims have a better one, among them the MEA8000,
  TMS5220 and SC-01A tables. Forty of the citations written on 24 December were
  drawn at random and opened: 35 right, 3 imprecise, 2 wrong, all corrected.

## 2026-12-24 — Twenty more passes against the documents

Two more rounds of ten, the third one also trying to refute the second.
Report: [docs/audits/bug-hunt-2026-12-24-rounds-2-3.md](docs/audits/bug-hunt-2026-12-24-rounds-2-3.md).

Disks and files:

- **A //c Plus can format a 3.5" disk.** FORMAT ended in an I/O error after
  wiping the first blocks: a write longer than a turn merged both turns, and
  the track kept its old length (`iicplus_format35`, `unidisk_control`).
- **CP/M**: POM2 writes only the 48 directory entries CP/M reads, not 64. A
  file past them was invisible to CP/M, which could write over it; such files
  are now pointed out in `ls` and the Disk Commander, listed apart from a
  visible file of the same name, and reached with `--unseen` (`cpm_disk_fs`).
- **3.5" sessions**: a damaged one can no longer write outside the track; one
  saved just before a whole-turn write completes keeps it
  (`session_writable_media`).
- **Recover deleted**: ProDOS 1.3 and later exchange the halves of an index
  block when they delete. Both layouts are read, and a file that fits both is
  offered as doubtful (`disk_file_import`).
- **Host folder**: a file whose end the guest moved past 128K is read, with
  zeros for the missing part; it made every save of the folder report a failure
  (`prodos_host_sync`). Names written by `nulib2 -ee` (`PIC#062000.bin`) keep
  their type and address (`host_file_tag`).
- **DOS 3.3**: garbage after the catalog's end no longer blocks adding a file
  (`dos33_disk_fs`). **BinSCII**: a part posted again replaces a damaged first
  copy. **Binary II**: sparse files are labelled (`disk_archive`).
- **ADTPro VSDrive**: a block damaged on the serial line is no longer
  acknowledged as written.
- **Disk II**: a drive follows the stepper phases already set when it is
  switched on or selected. A writable disk read as protected when phase 1 had
  been released while the drive was off (`diskii_drives_off`).
- **UniDisk 3.5 and Liron**: parameter counts, INIT, STATUS `$05` and CONTROL
  `$00` answer as the ROMs do; 524-byte READ and WRITE work, their 12 tag bytes
  not stored (`smartport_liron_parity`, `unidisk_control`). **CFFA**: a transfer
  that crosses the end moves the sectors that exist (`ata_block_device`).

Picture:

- **Le Chat Mauve Eve**: HR1, HR2 and HR3 each change the picture on their own,
  read off the card's decoder. HRDASH (`& GR 4`) draws dotted colour; HR3
  without HR2 in double hi-res is black. The pin roles are inferred
  (`chatmauve_dot_rules`).
- **Flashing text on a //e** switches between the character ROM's two glyph
  sets instead of inverting the dots (`videx_lowercase_char_rom`).
- **HGR Paint**: copied white keeps its shape at an odd offset, and the
  eyedropper reads a two-dot white as white (`hgr_paint_editor`).

Sound and speech:

- **Echo+**: the music chips are selected as on the board, so programs that
  drive all of port B are heard; the speech port keeps a byte sent to a full
  buffer; crossfeed and low-pass follow the schematic (`echoplus_tms5220`). The
  "Cricket / Echo (SSI263)" entry is now "SSI263 speech card": the Cricket was a
  serial box.
- **Phasor**: speech comes from one side; a second speech chip plays on the
  other. On a mono output it is half as loud as before (`phasor_card_smoke`).
- **S.A.M.**: reading `$C0nX` loads the DAC too (`sam_card`).

Printers and clocks:

- **Epson**: `ESC @` no longer ejects the sheet; `ESC !` and the priority of the
  pitches follow the FX-80 manual; the MX-80 profiles take the commands of their
  own manuals, and "Epson MX-80" now reads "Epson MX-80 Type II". **Diablo**: a
  reset keeps the paper (`imagewriter_escape`).
- **ImageWriter, 8510A, NEC**: form set-ups and vertical tabs work instead of
  printing as text; CAN keeps the settings; backspace, `ESC 2` and `ESC a`-`d`
  follow the manuals.
- **ThunderClock**: only a read of `$C0n8`-`$C0nF` clears an interrupt request;
  polling lost it (`clock_card_smoke`).

Cards, serial and network:

- **SoftCard**: the Z80's IN and OUT reach the Apple bus. **Appli-Card** and
  **Premium SoftCard**: Ctrl-Reset leaves the Z80 alone, a power cycle clears it;
  F12, POM2's own key, stops the Premium's too
  (`softcard_toggle`, `applicard_card`, `premium_softcard`).
- **Z8530**: an underrun without CRC delivers no frame, Enter Hunt interrupts,
  Zero Count shows in RR0 (`scc8530_smoke`). **Super Serial Card**:
  `$C0nC`-`$C0nF` read `$FF`. **Passport MIDI**: a bounded input queue.
- **Game port**: a controller's third button can be fitted (Machine menu). The
  144 addresses `$C000`-`$C08F` are checked against photographs of a real
  enhanced //e (`input_io_smoke`).
- **//c**: `PR#2` with nothing plugged returns instead of waiting for ever; a key
  press interrupts through the second port, so the firmware's type-ahead works;
  the ports hang up on RTS, as wired (`iic_printer_port`, `ssc_acia_smoke`).
- **FujiNet**, the built-in N: device: an HTTP error reaches the program,
  301 and 302 are followed with every hop behind the loopback fence, and what
  POM2 does not do (TCP, DELETE, rename, mkdir, JSON...) is refused instead of
  answered OK. An external FujiNet gets 6 s for a network call; a silent one
  stops the machine for 6.5 s, once, then is dropped (`fujinet_net_device`,
  `fujinet_card`).
- **Uthernet II**: DISCON on a closed socket does nothing. **Built-in NAT**: an
  IPv6 packet with hop limit 0 for the gateway is answered (`builtin_nat`).

Not changed, waiting for the owner: the length of the TransWarp's slow window
after a slot access, FORMAT writing zeros on POM2's own SmartPort bus drive, and
a `X.SYSTEM` file without a tag in a host folder.

## 2026-12-24 — Ten passes against the documents

Ten slices of the emulator read against data sheets, schematics, photographs
and measurements found on the web; every behaviour that was contradicted is
fixed, and about a hundred claims carry a better source.
Report: [docs/audits/bug-hunt-2026-12-24.md](docs/audits/bug-hunt-2026-12-24.md).

- **Sound/Speech I spoke 1.4 times too fast and too high.** The SC-01A was
  given the Apple's bus clock; the card has a trimmer the maker sets for
  720 kHz. The voice is now the same on NTSC and PAL. Ctrl-Reset no longer cuts
  it off (the chip has no reset pin), and the card has its one AY-3-8910
  instead of two AY-3-8913s. A session may carry four more bytes, which 1.3.3
  refuses (`mockingboard_smoke`, `host_pacing_law`).
- **AY volume**: levels 3 to 5 follow Westcott's published figures.
- **UltraTerm**: the cursor inverts its character; a write to video memory
  brings the card's picture back; the registers repeat over the sixteen
  addresses; RESET keeps the memory block; 6845 register 8 can blank the
  picture or hide the cursor. Read on the maker's schematic (`videx_ultraterm`).
- **E-Z Color**: the fifth-sprite flag rises one line earlier, the chip picking
  a line's sprites during the line above (`ezcolor_card`).
- **][ and ][+**: text flashes at 2.18 Hz, from the parts on Apple's drawing,
  not 2 Hz (`display_dirty_skip`).
- **A2R 3 captures not started at the index** convert to a full turn and keep
  their track angles. **A WOZ cut after its tracks** opens read-only with a
  warning; a cut inside INFO, TMAP, TRKS or a used FLUX map is still refused. A
  grown flux track updates the header's largest track (`exchange_media`,
  `woz_writeback_smoke`).
- **SCSI**: MODE SENSE returns its block descriptor, so SmartPort Set Block
  Size works; the 5380 reports a phase mismatch on the edge of REQ
  (`apple_scsi_firmware`). **3.5" drive**: sense register 3 is the eject latch
  (`smartport_35`).
- **FujiNet**: a channel read to its end reports error 136, not success
  (`fujinet_net_device`).
- **ADTPro Server**: over Ethernet a nibble track with a read error no longer
  shifts the copy, and a lost answer in a batched copy no longer shifts its
  blocks (`adt_engine`). A reply that is late, not lost, can still be stored
  twice: that is in the protocol.
- **Uthernet**: turning the receiver off keeps the frame being read and a
  transmit under way; a frame sent with its own checksum leaves without the
  four extra bytes. **Uthernet II**: a datagram that cannot be sent gives
  TIMEOUT (`uthernet_cs8900`, `w5100_socket_seam`).
- **Z8530**: an SDLC frame is delivered, and the transmit interrupt raised, once
  its CRC has gone out; a byte written meanwhile spoils that frame and starts
  the next, as on the chip; the vector
  tells a special condition before the character is read; unused bits of 5- to
  7-bit characters read 1; address-range matching; Reset Tx Underrun needs the
  transmitter on (`scc8530_smoke`, `scc8530_sdlc_recovery`).
- **Mouse card on a ][ or ][+**: its firmware waits for a beam signal POM2 did
  not give; the interrupt now starts in step with the screen. **//c mouse**:
  direction is right on falling edges, and $C048-$C04F all clear its interrupts
  (`mouse_card_smoke`, `iic_mouse_lle`).
- **Keyboard**: on a //e, with A held and B tapped, B repeats
  (`paste_smoke`).
- **Undocumented opcode $8B** gives the result read on Apple-side chips. 2379
  Tom Harte vectors that encode another chip's constant are left out, with the
  reason in their manifest (`cpu_undoc_bus_access`).
- **Zip Chip**: `$C05B` bit 5 follows `$C05F` bit 7, and any other write between
  the four `$5A` cancels the unlock (`zip_chip`). **Z80**: SCF and CCF use the Q
  register, checked against a real Spectrum's results (`z80_q_flags`).
  **`$C800` release**: the ThunderClock's width and RESET, and the byte the
  releasing access reads, per measured card (`c800_release`).
- Two readers then tried to refute all this before the commit: a write to
  `$CFFF` woke the UltraTerm's picture, an A2R capture from a slow drive lost its
  turn, a Z8530 frame lost its first byte. The three are in the tests.

Not changed, on purpose: an IRQ in the last cycle of a taken branch (CPU-001 has
the evidence), and the AY's registers after RESET, where two good sources
disagree.

## 2026-12-24 — SCSI messages and units, two Z8530 readings

- **The SCSI disks answer messages.** IDENTIFY names the logical unit, else the
  command does; ABORT and BUS DEVICE RESET free the bus with no status, in the
  middle of a transfer too (an aborted WRITE leaves its blocks as they were);
  any other message gets MESSAGE REJECT. Every message used to be ignored.
- **Units 1 to 7 are absent.** They used to answer as the same disk eight times.
- **FORMAT UNIT, MODE SELECT and VERIFY** no longer fail as unknown commands.
  FORMAT UNIT keeps the blocks, which the standard allows, and refuses a
  protected disk. **A ProDOS FORMAT call through Apple's firmware now works**
  (it gave $27): the firmware then writes a partition map, so a plain `.hdv`
  becomes a partitioned disk, as on the real card. MODE SELECT accepts only the values already in force.
  [B] X3.131-1986 and -1994, pages in the code. Pinned by `apple_scsi_firmware`.
- **Z8530**: RR1 All Sent always reads 1 in synchronous and SDLC modes, where
  /RTS follows WR5 at once; in Auto Echo the transmitter reaches nothing.
  [B] Zilog SCC User's Manual 1992, pp. 5-24, 4-11, 4-22, 2-39. Pinned by
  `scc8530_smoke`.

## 2026-12-24 — Sessions and rewind: three moments that were lost

- **A rewind into a sector write could cost that sector.** When the resumed
  write was then cut (the other drive selected, the motor stopping), the
  sector stayed half written and its track was refused at the save: the copy
  it is put back from was in no rewind frame. A frame taken during a write now
  carries it, a few hundred bytes (`rewind_disk_write`, cases 6 and 7).
- **A session saved within 256 cycles of a Disk II head step** forgot that the
  step could still be cancelled, and came back with the head half a track off.
  It is in the new optional `D2STEP` section, which an older POM2 skips
  (`session_writable_media`).
- **//c, SmartPort stub:** a rewind or a session landing inside an interrupt
  taken in the stub's `$C800` code returned into the internal ROM. The machine
  snapshot now holds which interrupts owe the window back
  (`iic_onboard_smartport`).

## 2026-12-24 — ADTPro Server: a lost ACK, and one unsavable volume

- **Nibble copy: the last packet of a track sent again is answered.** When its
  ACK was lost the client repeated it, the server expected the next track and
  answered NAK, and the fourth repeat cancelled the copy; sent 26 blocks at a
  time, the repeat was even stored as the next track. The repeat is now
  recognised by its number and its bytes, answered as the first time and
  dropped; another packet is still refused. Pinned by `adt_engine`.
- **Stopping with one VSDrive volume that cannot be saved** no longer drops the
  other drive's queued writes into a rescue copy: they land in its image.
  `adt_volumes` pins what a stop leaves: every queued write in the images, or
  one whole copy of the volume that cannot take them.

## 2026-12-24 — Small open points closed

- **Changing a SmartPort drive's type tells where the disk went** when its last
  save had to go to a `.guest-…` copy, as an eject does. The command now saves
  through `flushOutgoingBay`, like a mount (`storage_deferred_diversion`).
- **The 3.5" panels say when an image is damaged** and held read-only; only
  the log did.
- **An unreadable kiosk ROM folder list is left as it is.** It was read as
  empty, and the next change wrote that over it (`kiosk_navigation`,
  `settings_roundtrip`).
- **A corrupt JPEG no longer overflows a signed integer** in `stb_image`
  (local patch; same pixels on 3000 altered copies of one file, decoded with
  zeroed memory: 2.30 also reads uninitialised memory on a corrupt file).
- **Two test runs on one computer no longer share their files.** Fixed names
  in the temporary folder now live under `pom2test::tempDir()`, a folder per
  process removed at a normal exit (about 190 test files).

## 2026-12-24 — Two Basic profiles, the 5.25" drives first

- **"Basic //e" and "Basic //c" replace the built-in "Basic"**, which had no
  hard disk and an empty 3.5" card. The first is an NTSC //e Enhanced, 128 KB,
  composite, the second a PAL //c with the Mockingboard 4c; both have a sound
  card, a hard disk and 3.5" drives (`ConfigProfileStore`,
  `config_profile_store`). A "Basic" already opened stays in the list.
- **The Drives window lists the 5.25" drives first**, in every profile; a hard
  disk or a 3.5" drive in a higher slot came before them (`drive_rack_mount`).
- **Starting a disk no longer costs the SmartPort card a drive.** The first bay
  took the disk's kind, so a card with a 3.5" drive and a hard disk ended with
  two of the same (`hdv_free_bay`).

## 2026-12-24 — Windows: hard disk images are saved again

- **No hard disk image could be saved on Windows** (v1.3.3 too): the save read
  the image and still had it open when it replaced it, which Windows refuses
  ("Access is denied"). The writes were retried, then kept as a `.guest-…`
  copy at the quit. Floppies and 3.5" disks were not concerned. Found by the
  session-end test; the Windows CI job now runs `block_autosave` and
  `media_contract`, which save hard disks.

## 2026-12-24 — Windows: signing out or shutting down saves like a quit

- **The end of a Windows session killed POM2 before its quit saves.** GLFW
  answers neither of the two messages, so settings, window layout, recordings
  and a disk write under a second old were lost. They are now written inside
  `WM_ENDSESSION`, media and settings first (`SessionEndHost.h`,
  `MainWindow::saveForSessionEnd`). Pinned by `tests/windows_launch_test.ps1`.
- **A disk that cannot be saved there leaves a rescue copy**, as at a quit: the
  copy was made by the cards' destructors, which a killed process never runs
  (`EmulationController::rescueUnsavedMedia`; `media_rescue`, case 4c). The
  Windows test now modifies a hard disk and a floppy, blocks their save, and
  has Windows close POM2 through the Restart Manager.

## 2026-12-24 — CLAUDE.md is short again

- **From 120 KB to 8 KB.** It is loaded at every session and had grown into a
  second DEV.md. It keeps each rule in one or two lines; the full text moved
  unchanged to `docs/conventions.md`, `docs/subsystem-map.md`,
  `docs/machine-reference.md` and `docs/distribution.md`.
- **Removed**: the eighteen one-defect audit notes of 2026-12-06, each already
  told by its entry of that date below; `error.log`, a MAME trace; and
  `dedupe_manifest.txt`, the output of an old run over disks that left the tree.
- **Closed backlog entries are two lines** instead of a page: the date, the
  test that pins the work, and the limits still true. Thirty-one entries keep
  their heading and anchor; the full account is in this file, DEV.md and git.
- **The research report of 2026-11-18 and its five notebooks removed**: most of
  it has shipped or is in the backlog. The eight ideas recorded nowhere else
  went to `docs/backlog/possibilities.md`, the WOZ fixture links to
  VALIDATION-009. `reports/Digidream-SID-AY-AB.zip` stays (AUDIO-014).
- **Five early diagnostic programs removed** (`cpu_smoke`, `disasm_smoke`,
  `iic_dump`, `rom_basic`, `rom_boot`): they were no ctest test, and
  `pom2_headless` and the real tests cover what they printed.

## 2026-12-24 — Rules in the docs that blocked work for no reason left

- **The scope ruling says what the rest of the docs already said**: a frozen
  or parked item reopens on a named need *or* an explicit request (two places
  said "only" the first). The Disk II row no longer asks for a verbatim MAME
  port, which contradicted "the silicon is the reference". Shipped cards,
  closed gates and old line counts left the rules that quoted them.
- **File-size ceilings**: lowering one needs no decision, raising one takes a
  written reason in the budget file.
- **Two TODO waits closed**: the SSI-263A dump is in `pom2_firm_202612`, and
  `ai_control_rebind` passed on Windows (CI run 51330751581).
- The audit briefs no longer impose the file name of 2026-11-01, which would
  have written over the first reports.

## 2026-12-23 — Six points the bug hunts had left to the owner

- **//c serial ports: a carrier change interrupts as soon as DTR is on.**
  POM2 also asked for the receiver interrupt to be enabled, WDC's and
  Rockwell's reading of the 6551. Synertek's sheet, Apple's //c manual (its
  recipe enables the line interrupts with `$0F`), the //c ROM and MAME all say
  DTR alone. The Super Serial Card keeps the other rule: POM2 ships its
  interrupt switch on, where Apple shipped it off, and a ProDOS with no handler
  would stop at `RESTART SYSTEM - $01` (`ssc_acia_smoke`).
- **SCSI: a drive says it was powered on, reset or given another disk.** The
  UNIT ATTENTION of X3.131, which Apple's firmware tests for: the first command
  is refused once, INQUIRY is served, REQUEST SENSE reports it. A disk changed
  under a running system gives one I/O error, as the firmware decides. It had
  been put off because it cost a ProDOS error after a power cycle; the cause was
  POM2, which **kept the card's RAM through a power cycle**, so the firmware
  thought the chain already scanned. That RAM now goes with the power
  (`apple_scsi_firmware`).
- **The Speaker SFX editor asks before a bank cue replaces your sound** when it
  was changed and not exported (`sfx_editor_ui`).
- **macOS: POM2 declares itself an editor of disk images**, not a viewer: it
  writes to them. It still never takes a file type from another program.
- **An RF64 file with a short `ds64` chunk is refused at the chunk**, before
  the size wraps round; the bound on seeks stays behind it
  (`cassette_hostile`).
- **CI fetches four more dumps** (SC-01A, SSI-263A, UniDisk 3.5, SCSI Rev C)
  from POM2's ROM archive, where they already were, so the tests that skipped
  their second half for want of them now run it. No new upload.

## 2026-12-23 — The Basic profile shows the drives and the whole screen

The built-in "Basic" profile promises the screen large with the drives beside
it. Its first launch opened with the Drives behind the Disk Library's tab, and
with the Monitor II frame around the picture: the Emulation layout only takes
the frame off when a user picks it. The profile now has a layout of its own,
Drives over the Disk Library, both in view, and no frame. A Basic profile
already opened keeps its layout; **Restore original…** in the profile dialog
gives the new one (`config_profile_store`).

## 2026-12-23 — Third series of ten passes: the second one's result, and what it had not read

Report: [docs/archive/bug-hunt-2026-12-23-round3.md](docs/archive/bug-hunt-2026-12-23-round3.md).

**Disks and saves**

- **libretro: loading an archive again could replace a disk and delete the
  player's copy.** An archive holding GAME.dc42 and GAME.po had its GAME.po
  taken for the DiskCopy image's old form on the second load, and GAME.2mg was
  deleted with its writes (`libretro_archive_content`).
- **A closed terminal no longer loses the last writes.** SIGHUP killed POM2,
  `pom2_headless` and `pom2_adt` without the quit saves; it now ends them as
  SIGTERM does (`HangupSignal.h`), and stays ignored under nohup
  (`headless_hangup`).
- **Liron: a refused hard disk no longer takes the 3.5" out of its unit.** The
  two-phase mount retired the 3.5" before the new image was accepted; it now
  adopts first, as the one-phase mount does (`liron_chain`).
- **A stale data prologue in a gap no longer blocks a floppy save.** Both
  sector decoders stepped over a whole data field that had not decoded, and
  lost the real sector behind it (`disk_writeback_smoke`).
- SmartPort: the first WRITE BLOCK after an interrupted transfer no longer
  fails with $27 (`smartport_card_smoke`).
- libretro: a cheat no longer follows into the next game (`pom2_libretro_abi`).

**The machine**

- **Z8530 SCC: the character being sent is always completed.** Clearing Tx
  Enable, changing the length or changing WR4 in mid-character dropped it and
  could hang the transmitter; so could stopping the baud-rate generator, or a
  channel reset with a rate change pending. After a break the transmitter
  comes back. In SDLC, a disabled transmitter leaves no bytes at the head of
  the next frame. [B] Zilog SCC User's Manual 1992, pp. 2-21, 2-39, 4-21, 5-10,
  5-14, 5-21. A test pinned the old behaviour, which the manual contradicts;
  it is reversed.
- Apple II SCSI Card: sense data ends with the next command ([B] X3.131-1986
  p. 63); a REQUEST SENSE after a successful command could report an old error.
- **An old picture no longer comes back on a green or amber monitor.** The
  afterglow faded only in the rows a graphics mode painted: after a spell of
  text, or with the window hidden, the previous picture reappeared at 85-96 %
  of its brightness however long ago it was. The whole screen fades with the
  machine's frames now (`display_persistence_smoke`).
- E-Z Color: with the display off, a backdrop change or an unblank in mid-line
  took the whole line; it now starts at the beam (`ezcolor_card`).
- **Rewind returns to a frame at the frame's own speed.** A frame from before
  an accelerator speed change came back under the current one, and the cards'
  clocks were rescaled (`rewind_transport`). A rewind no longer loses the
  AppleWin mouse card's next interrupt (`mouse_card_applewin_smoke`) nor a head
  step cancelled by opposing magnets (`rewind_slot_state`), and on a //c+ it
  keeps the IWM's write window (`iwm_mig_snapshot`).

**The windows and tools**

- Disk Commander: Escape in the F4 editor threw away what was typed, then
  asked whether to discard it; it asks first now. A host text file keeps its
  line endings. Deleting or moving a host file whose `.pom2-deleted` backup
  exists makes `.pom2-deleted-2` instead of stopping.
- Disk Commander: names go from A to Z under the ascending arrow, which is also
  how a panel opens; they were listed from Z to A. Folders stay first.
- A number typed into a slider with Ctrl+click stays in range. The animation
  Frame slider could read past the end of its data (`slider_clamp`).
- Command palette: typing puts the selection back on the best match, so Enter
  no longer runs another command.
- Debugger tools: the VS Code adapter maps a macro's bytes to the line that
  calls it, keeps Windows paths and reads cp1252 `.dbg` files. In an ACME
  report, `<` and `>` take ACME's priority and a constant set in a false `!if`
  no longer moves a block. The OS-call trace shows each unit's volume or error
  for ON_LINE, an extended SmartPort DIB's name and size, and CP/M's drive
  `?`. The I/O names know the //c's mouse switches and offer no //e switch on
  a ][; `$FF59` is OLDRST, `$FF65` MON. The heatmap's Go to refuses an AUX bank
  the machine does not have.
- Browser: Copy link says when a //c Plus's own 3.5" disks are left out
  (`drive_rack_mount`), and an iPad, which presents itself as a Mac, starts
  with the audio buffer a phone gets (not tried on an iPad).
- Linux: the window names its launcher (`StartupWMClass=POM2`), so that a dock
  can group the two (`window_class`; not tried on a Linux desktop).
- A disk named beside `--session-load` is replaced by the session: POM2 logs it.
  `build_wasm.sh --help` prints clean text on macOS. The AY Keyboard's clock no
  longer shows 60 seconds.

**Documentation.** About eighty passages corrected against the code or the
source they cite: page numbers of the IIgs Firmware Reference, ROM addresses of
the UniDisk 3.5, the medium-colour table's four differences, the TMS9918A
palette's source (TI Table 2-3), the No-Slot Clock drivers' probe order, the
Epson margins and tabs, the memory map's missing rows. The ALS CP/M Card's map
PROM has been dumped by a third party and confirms POM2's bank-0 map.

Finished items leave TODO: the Paint Editor's preview of the bytes a stroke
touches with its phase lock and the Sprite Editor's pivots, collision
rectangles and exports (`4a3e194a`), and the AY Inspector (`f2e5404c`, without
the optional solo/mute), all of 2026-12-15.

## 2026-12-23 — Ten more adversarial passes, on the result of the first ten

Report: [docs/archive/bug-hunt-2026-12-23-round2.md](docs/archive/bug-hunt-2026-12-23-round2.md).

- **A file whose read fails half-way is an error everywhere it would be
  kept.** On a Mac such a read looked like the end of the file ([D] LLVM
  19.1.0 `basic_filebuf::underflow`, and measured): the settings came back as
  their first 4 KB and the next save wrote those over the rest, the print
  history deleted the sheets the missing rows named, and the disk tools' `put`
  stored part of a file with exit 0. `ReadWholeFile.h`, `read_whole_file`.
- **When the system refuses a thread, POM2 says so and goes on.** The floppy
  autosave kept a job nobody would run and quitting waited for ever; the AI
  server, the serial card, the ADTPro Server, the print history, the ROM
  download, the LaserWriter, the FujiNet link, the MIDI output and media from a
  URL let the exception out (`thread_refused`). A LaserWriter job that stops on an internal error no
  longer leaves the printer busy, and the telnet and AI servers no longer
  count as running once their thread has ended.
- **Disk tools.** Two `pom2_dos33`, `pom2_prodos` or `pom2_cpm` commands
  started together on one image take turns: one of the two files was lost, with
  exit 0. `get` onto a full disk leaves the old file whole
  (`disk_tools_smoke`).
- **macOS MIDI out.** A CoreMIDI port that could not be created is reported at
  the next open too, instead of sending the notes nowhere.
- **3.5" WOZ and MOOF.** A track written by the emulated controller reads back
  through the block service: bits were placed on a fixed cell grid by absolute
  time and slipped, so those sectors read as zeros although the flux in the
  file was right (`disk35_flux_write`). An image with an unreadable track
  record mounts read-only and the log says which tracks, as a 5.25" WOZ does;
  the record was skipped in silence and the image stayed writable
  (`moof35_load`).
- **Host folders and 2IMG.** Mounting the same host folder again while the
  guest writes to it no longer brings back a volume without the last write; a
  guest that never stops gets a refusal (`storage_folder_eject_race`).
  `pom2_prodos` and the Disk Commander open 2IMG images whose data starts at
  byte 52, as the drives do.
- **A damaged window layout is caught in every form ImGui reads.** With lone CR
  line ends or `[Docking] [Data]`, a broken dock tree passed POM2's check and
  could hang or crash every launch (`user_layouts`).
- **Files read more exactly.** A `.gz` made of several members is read whole
  ([B] RFC 1952 § 2.2): two equal members gave half the file with no error. A
  BDF font's font-wide width is used ([B] BDF 2.2), and a font cut short says
  how many characters were read. A session whose accelerator multiplier is
  below 1/64 is refused: a crafted value near 0 stopped the video beam.
- **Disk links: the local-host fence held only against plain spellings.**
  `http://127.0.0.%31/`, given or reached by a redirect, passed POM2's checks
  as an unknown name while curl decoded it: with a proxy or a `no_proxy` list
  in the environment, this computer's own services could be reached (brought
  in by the proxy rule below, never released). A host holding `%`, a space, a
  control byte or a non-ASCII byte is refused on every hop, an accented name
  being written in its `xn--` form, and only a plain host name is left to the
  proxy to resolve. POM2 alone now decides between the direct way and the
  proxy, whatever the curl version makes of `no_proxy`; CIDR blocks are
  understood; a brief 503 is retried again; a firewall that accepts a
  connection and says nothing gives way to the proxy after 30 s ([F] chosen).
  `media_source`.
- **Network fences.** Azure's platform address 168.63.129.16, Scaleway's
  metadata service fd00:42::42 and the EKS Pod Identity Agent fd00:ec2::23 are
  refused to the guest, whatever `uthernet_allow_loopback` says (the two IPv6
  ones in the built-in NAT, the only path that carries IPv6).
- **Network cards.** The built-in NAT answers a TCP keep-alive that carries no
  data, at most once a second (a guest rewound over one byte sends what looks
  like one, and the two sides answered each other without end): a guest could take a live idle connection for dead, and the test that
  sent one never looked at the answer. One failed `accept()` no longer closes
  an Uthernet II's listening socket. A listener port outside 1-65535 in the
  settings means the default port: cut to 16 bits, the card listened on a port
  the fences did not know. The CS8900A's RxMISS starts over after 3FFh ([B]
  DS271F5 § 4.4.14) instead of stopping there. The ADTPro Server refuses a
  Speediboot file above 65535 bytes, which went out whole under a cut length.
- **Mouse card (the default one): CLEARMOUSE no longer loses an interrupt.**
  It zeroes the position and nothing else ([C] 341-0269 `$51B`, [B] AppleMouse
  II User's Manual p. 47). A button or movement interrupt pending at that
  moment was dropped, as in AppleWin, and SERVEMOUSE did not claim it.
- **ThunderClock: the chip's two command groups are independent** ([B] NEC
  data book p. 796). Setting the interrupt rate no longer stops the time being
  shifted out, nor the 1 Hz output; a Time Set in test mode gives 32 Hz.
- **Videoterm: the bus follows Videx's own schematic** (V8010). The 6845
  answers on every even/odd `$C0nX` pair, any access to `$CE00-$CFFF` releases
  the `$C800` window, and RESET leaves the video RAM window where it was. POM2
  followed MAME on all three; the v2.4 firmware cannot tell the difference.
- **Hard disks.** A raw `.po` or `.image` larger than 800 KiB opens as a hard
  disk, up to 32 MiB: it was refused as "not a disk image", though `pom2_disk`
  writes such files. The drive panels' lists show images whose extension is in
  upper case, and their Browse filters come from one set of lists
  (`pom2::image_files`).
- **ATA, ProFile, `pom2_disk`.** After a multi-sector transfer the ATA address
  registers stay on the last sector ([B] SanDisk CF manual §§ 5.1.11-14); the
  test pinned the wrong end. The 10 MB ProFile names itself one, and a reply
  other than $55 gets the four status bytes at once, both from the drives' own
  firmware. `pom2_disk new --dos33 --volume N` writes N in the address fields of
  a .woz or .nib, which all said 254.
- **The Epson RX-80 no longer obeys `ESC !`** ([B] Epson's RX manual
  App. H p. H-1 has no such code; FX manual vol. 2 App. D p. 287: FX only). The parameter byte is still consumed.
- **Vendored audio decoders.** stb_vorbis 1.22 → 1.25 (CVE-2026-89266 and
  -5317: a crafted `.ogg` cassette wrote past a buffer). miniaudio: a WAV with
  an undersized chunk, even named `.ogg`, hung the cassette loader
  (CVE-2026-150624); two upstream checks and a seek bound of POM2's own.
  Pinned by `cassette_hostile`.
- **CI and release.** The release job installs cc65: `adbe2999` had added it
  to CI only, so the next release would have failed after its three-hour
  build. `check_release_test_deps.sh` holds the two lists together.
  `check_doc_refs.py` checks every relative link and anchor,
  `check_file_sizes.sh` covers `libretro/`, `pom2_dap`'s test is registered.
- **Sources read this time**, cited where they apply: the Synertek SY6551
  sheet (the SSC's own 6551), the SSI 263A sheet, the VGM 1.71 text, the
  Videoterm schematic, the ProFile's Z8 firmware, NEC's 1983 data book, the
  Eve and Video-7 manuals as page images. Whether a 6551 masks a DCD/DSR
  interrupt with the receiver's disable bit is recorded as an open choice: the
  makers disagree.

## 2026-12-23 — A disk link uses a proxy only when it is the one way there

Owner's rule. With a proxy in the environment, curl sent it every disk URL,
even one this computer could reach, and the address pin and the local-host
fence had no effect. And a redirect to a name only the proxy resolves was
refused, so links that redirect to another host did not open on such a
network. Each hop is now tried directly first, pinned; the proxy is asked
when the name does not resolve here or the server cannot be reached. A local
address, or a name that resolves to one here, stays refused by either way.
Pinned by `media_source`.

## 2026-12-23 — The browser's Floppy Emu folder holds DIX v1.1 with the RETURN fix

`floppyemu/` still held upstream's v1.0. Upstream's v1.1 (DIGIDREAM on a 6502
//e, the menu on Video-7 cards) does not touch the launcher: its `$D02C` bytes
are those of v1.0, and RETURN before any arrow key still wedges it. Measured
with `dix_return_crash_probe`, RETURN at 20 s: v1.0 and v1.1 both `RUNAWAY:
BRK at $17E4`, picture frozen to the end; `DIX-fix.po` starts the automatic
tour with the picture moving, for RETURN and for SPACE, and RIGHT then RETURN
still runs the chosen part. So the folder gets `DIX-fix.po`, which
`make_dix_fix.py` rebuilds byte for byte from the v1.1 release.

The A2FileCmd 0.9.6 checksum list, whose files no longer ship, is removed.

## 2026-12-23 — Ten adversarial passes over the whole tree

Report: [docs/archive/bug-hunt-2026-12-23.md](docs/archive/bug-hunt-2026-12-23.md).
Ten slices, each read against the code and against its primary documents on
the web, then fixed. "Regression" marks what came in with the work of the day
before (`adbe2999`).

- **Saves refused on a good volume** (regression). The protection against an
  empty mount point compared the volume of the image FILE with the volume of
  the folder a copy goes to. Three healthy set-ups differ there: an image
  mounted through a link to another volume, a volume mounted again under a new
  device number, and overlayfs ([B] kernel `overlayfs.rst`: a file may report
  another `st_dev` than its folder). A diverted hard disk's copy was then
  refused for ever and the guest's writes stayed in RAM until the rescue at
  quit. The folder's own id is recorded now, and a changed one refuses only
  when the image itself is missing. Hard disks and floppies; `media_rescue`
  case 8. Its case 7 now really removes the image while the volume is away: it
  used to keep it there, which is the very case that must save.
- **2IMG images with a 52-byte header** opened in a drive's own panel and not
  by drop, command line or Disk Library, nor as a VSDrive volume (`cli_kiosk`,
  `adt_volumes`).
- **`pom2_cpm get` stays in the current directory.** A CP/M entry named
  `../X.COM` was written there; the tool asks for an explicit host name, as
  `pom2_dos33` and `pom2_prodos` do (`disk_tools_smoke`).
- **IWM and UniDisk.** An odd read of the data register no longer clears the
  byte: it drives nothing (yesterday's rule), so nobody read it.
  In slow mode the two waits that go with the first asynchronous load are 14
  ticks too (regression; [F] for those two; every Sony write runs in fast mode). A routine
  downloaded to a UniDisk whose bay was empty when its ROM started found the
  motor stopped and read noise (regression): the motor is on for it ([F]).
- **3.5" and block media.** Eject All saved a disk in a SmartPort unit past
  the card's unit count, then left it mounted without a word
  (`storage_bay_settings`), and a rebuild forgot the diverted copy of such a
  unit. A guest write made while a ProDOS host folder is being saved, because
  another medium is mounted over it or the unit's type changes, was taken for
  a host edit at the next save and could go to `.pom2-conflicts`
  (`storage_folder_eject_race`). In a WOZ or MOOF, a transition written in the
  last half cell of a turn is cell 0's; it was dropped (`disk35_flux_write`).
  An .hdv mounted in a unit once lent to a host folder is saved with its own
  type; a legacy write-back key also protects the copy already mounted in a
  Liron, DAN ][ or SCSI bay (`media_notch`); connecting an external 3.5" drive
  is saved at once.
- **Cassette.** REW then PLAY with no machine time between them, from the SDK
  or `--rewind --play`, played on from where the tape stood (regression):
  `CassetteDevice::finishRewind`. The SDK's rewind releases a pause, which
  held it for ever; REW pressed twice no longer moves the tape forward
  (`pom2_core_api`, `cli_runner`, `cassette_hostile`).
- **Audio.** Choosing "Automatic" for the device buffer while it was already
  the choice, during the start-up, made the wide 1024-frame buffer permanent
  (`audio_coordinator`).
- **UltraTerm: BASIC's INVERSE is inverse.** The firmware leaves the character
  attributes to the card's DIP switches (control 2 bit 7), which POM2, as
  MAME, drew as plain text. The switches as shipped are modelled from the
  manual, § 5.d (`videx_ultraterm`).
- **3D voxel view.** A render-target size the driver refuses left the old
  texture attached and was taken as current (`voxel3d_targets`, a fourth GL
  test in CI).
- **Network.** A disk URL opens again when its host also resolves to an
  fe80:: address (regression), and on a network where only the proxy resolves
  names (redirects to such a name: see the proxy entry above). A `location` line in the
  user's `.curlrc` no longer takes curl past POM2's redirect checks. The
  FujiNet relay really closes a silent peer gracefully, on the link's own
  thread: yesterday's fix ran after the peer had been dropped and did nothing. A
  failed TCP send raises TIMEOUT in the Uthernet II's Sn_IR ([B] W5100 data
  sheet v1.2.8 p. 29), so a driver no longer waits for ever. The MCP "unsupported
  protocol version" error carries its required `requested` field.
- **Printers.** Delete on a Print history row deletes the page instead of
  opening it (`imagewriter_ui`, the first test of the real panel). The
  LaserWriter's Diablo 630 mode keeps each character's width in proportional
  spacing when the program also set the HMI, and obeys `ESC BS` ([B] Diablo
  90440-00A §§ 3.9.3, 3.24.7). "Print now" stops at paper-out inside an
  `ESC R` run. On the NEC PC-8023A, `ESC` + an ASCII digit 1-6 no longer
  swallows the text after it ([F]).
- **Written, then judged.** Several writers tested the stream before closing
  it, so a full disk read as success: Save BASIC listing (in a browser, an
  empty or cut download), "Save raw stream", the PostScript job, the libretro
  core's playlist copy, `pom2_corpus`'s report, media copies and video index,
  `pom2_headless`'s PPM.
- **`pom2_corpus --bless`** took an expectations file it could not read for an
  empty one, and replaced it with the titles that ran (`corpus_bless`).
- **Desktop.** The FASTChip //e is offered on the //e only: ticking it on a
  //c took a working Zip Chip out. Loading a session of another machine also
  sets that machine's display board rule, motor pitch and automatic drive
  sounds. A recording whose save fails while another one runs no longer
  overwrites that one's session, which is now handed over under the lock. The
  Abstraction Levels panel says what the machine really decodes. `.d13` images
  appear in the Disk II lists. Memory Viewer: Up/Down with no selection
  suspends "follow". The Paint editor names GR and DLGR files as such.
- **SDK.** A No-Slot Clock start date of 2^40 s or more is refused, by
  `attachNoSlotClock` and `loadState`: the sum with the elapsed time
  overflowed.
- **Tests that did not test.** The Mockingboard "silence is exactly zero" case
  was written and never called; the Hayes case passed when it had no port to
  run on, and says SKIP now. Four tests registered under a condition join the
  registered-names ratchet. `libretro_content_vfs` is the first test of the
  libretro core's VFS copy.
- **Nothing found** in the CPU, memory and accelerator slice, by reading and
  by 18 million lockstep steps of the fast bus path against the slow one.
- **Documentation.** Comments and passages in every slice corrected against
  the code and the sources, dead links replaced, the Language Card's power-on
  bank settled ([B] Sather, *Understanding the Apple IIe* p. 5-24: bank 2).

## 2026-12-22 — Open points of the three rounds closed

Report: [docs/audits/bug-hunt-2026-12-22.md](docs/audits/bug-hunt-2026-12-22.md#fourth-pass--the-open-points-the-same-day)
(fourth pass). Each slice closed the TODO rows of the three rounds it could
settle in software; what only real hardware or the owner can settle stays in
TODO.

- **IWM and Sony.** A stopped Sony 3.5" drive passes no flux:
  `Sony35Drive::nextTransition` served the disk with the motor off, where [D]
  MAME floppy.cpp:1177-1178 @ mame0289 returns no transition while `m_mon` is
  set, and every firmware strobes MotorOn before it reads; with the motor
  stopped the IWM now shifts its noise, as for an empty drive. The bench
  `sony35_iwm_read_path` had read without a MotorOn half the time (it strobed
  register 2 with side 1 still selected, which addresses register $A); it now
  selects side 0, checks that the motor runs and reads once with MotorOff,
  where nothing must decode. Two rules from [B] the IWM spec rev 19 (page
  images): an asynchronous write loads its first byte "seven CLK periods" in,
  which is 14 FCLK in slow mode (p. 2; POM2 and [D] MAME iwm.cpp:483 @
  mame0289 waited 7 in every mode — every Sony write runs in fast mode, so
  nothing in the corpus moves); and A0 is /READ, so an odd read drives nothing
  (pp. 5, 7): `IWMDevice::read` still returns the register as MAME does,
  Memory's //c-class path, `LironCard` and `IIcExternalSmartPort` answer the
  floating bus, and the rear SmartPort bus no longer gives up a reply byte to
  one ([C] the //c Plus and Liron ROMs discard every odd read they make; the
  UniDisk 3.5's and the 341-0438-A card's own buses keep the register, [F]).
  ROM 255's `$C5` page is the mouse's, not PR#7's: [C] `$C59B` and `$C5AC` are
  the decimal conversion behind the mouse's INPUT, called from `$C7B6`,
  `$C7C1` and `$C7D2`, and PR#7 goes from `$C700` to the `$C6` page's boot
  (`$C60B`) with drive 2 selected, without a `$C5` byte. A new case runs PR#7
  on the 16 KB //c with the `$C500` stub armed and an 800K medium in the
  slot-5 card: ProDOS 2.4.3 boots from drive 2. The reset's disarm stays, for
  the mouse's INPUT; CLAUDE.md said the calls were PR#7's. (The DOS 3.3 System
  Master does not boot from drive 2 in POM2, stub or no stub: its second stage
  goes back to drive 1 — not examined further.) Pinned by `iwm_device_smoke`,
  `iic_onboard_smartport_smoke` and `sony35_iwm_read_path`.
- **CFFA, ATA and Pascal areas.** The ATA device refuses the commands it does
  not implement. Every opcode outside the list it serves used to complete as a
  clean no-op, so a driver that sent FLUSH CACHE, a DMA transfer or STANDBY
  was told it had worked; they now end with ABRT and ERR, the registers
  untouched, as [B] ATA-2 rev 4c § 7.20 and § 6.2.8 say, and so do the SET
  FEATURES values outside ATA-2 Table 14 ∩ the SanDisk CompactFlash table (§
  7.29). Nothing the CFFA 2.0 firmware does changes: its two dumps issue
  IDENTIFY, READ SECTORS and WRITE SECTORS only ([C] one write to the command
  register in each, read off a disassembly). Added on the way, as ATA-2
  requires: READ/WRITE without retries, READ VERIFY, SEEK, and the optional
  RECALIBRATE and WRITE VERIFY. A ProDOS volume's Pascal area is checked
  before POM2 writes to it: a ProFile volume shared with Apple Pascal holds a
  `PASCAL.AREA` (storage type $4) that the Pascal ProFile Manager grows down
  from the end of the disk, and `verify` (every put, rm and mkdir) now also
  refuses an area that does not end on the last block, has no `PPM` header, or
  lists a pseudo-volume outside its blocks — any of them could let a new
  ProDOS file take a Pascal volume's blocks. Checked on the one PPM-written
  volume found (an example image on Asimov, four pseudo-volumes): accepted,
  and a 300 KB file written beside it left every Pascal block untouched. CFFA
  images over 32 MiB stay refused; the design that would lift the cap is in
  TODO. Pinned by `ata_block_device` (all 256 opcodes, all 256 features) and
  `prodos_disk_fs`.
- **Network and the AI control server.** A disk URL's FIRST host is now
  checked like a redirect's: a name that resolves to this machine (a rebinding
  DNS answer) is refused before curl runs, and the name is pinned with
  `--resolve`; a host the user named local (localhost, 127.0.0.1) is still
  theirs to reach. Names are resolved in both families (`resolveBounded` takes
  an address family), so an IPv6-only host is no longer refused. An
  extensionless link that serves a zip, gzip or 7z gets the archive's ceiling
  from the body's first bytes. The SSC telnet listener and the FujiNet
  SP-over-SLIP listener close their clients gracefully, as the AI control
  server does (never on the CPU thread). The AI control server refuses
  `Host: localhost.` (owner decision applied: Safari sends no Fetch metadata
  there, and no client adds the dot itself, [B] RFC 9110 § 7.2; revert in
  `hostHeaderIsLoopback`). The Uthernet II now drives its slot IRQ from the
  W5100's /INT, (IR & IMR) != 0, as its schematic wires it ([B] the card's
  manual and the W5100 data sheet); no known driver arms IMR, so they run as
  before. New tests: `network_card_settings` (`configureUthernetII` driven
  directly), `ai_control_rebind` (portable, so the Windows job runs it), and
  new cases in `media_source`, `ssc_tcp_transport`, `sp_over_slip_link`,
  `uthernet2_w5100_smoke`, `session_cards_net` and `ai_control_server_smoke`.
- **Media, cassette and tunes.** A save onto an empty mount point: a Linux
  static mount point (`/mnt/usb` from fstab) keeps its empty directory when
  the volume drops, and that directory is the root file system's. The floppy
  "gone" rule of 2026-12-17 wrote the image again there and called it saved; a
  hard disk's diverted `.guest-` copy, and the rescue at quit, went there too
  — on the wrong disk, hidden under the volume once it was mounted again. The
  file system the image was read from (`st_dev`) is now recorded at mount
  (`MediaFileStamp::volume`); a save that finds nothing at the name and its
  folder on another file system writes nothing, keeps the medium dirty and is
  retried until the volume is back, and the rescue goes to the fallback folder
  (`mediaFolderOnItsVolume`, `noteMediaFolderOffVolume`). The device alone
  suffices: a mounted volume's root is always on another device than the
  directory it covers. Cassette: STOP then PLAY carries on. PLAY restarted a
  program tape from its start, so the second program of a multi-program tape
  was reachable only with PAUSE; a deck's PLAY engages where the tape stands,
  and REW, or loading the tape, goes back to the start. Two phase defects this
  exposed are fixed with it: STOP zeroed the countdown of the half-cycle under
  the head (a resumed tape played the rest inverted), and a REW let go
  part-way left the input level inverted. Owner decision, revert point
  `kPlayResumesWhereStopped` in `CassetteDevice::playTape`. YM2/YM3 files with
  trailing bytes stay refused, now on evidence: Leonard's format page
  describes only YM6, ST-Sound counts `(size-4)/14` frames, and a survey of
  the 415 YM2!/YM3!/YM3b files of the BrainBug ST-Sound archive and Modland
  found every one exact (4 + 14n, YM3b 4 + 14n + 4): no file needs the
  tolerance, and a cut file it would accept plays every register plane
  shifted. Pinned by `media_rescue` case 7 (a faked volume) and
  `cassette_hostile` case 8.
- **Disk Commander and keyboard.** The Disk Commander opens an image or an
  archive off the UI thread. Reading a 32 MiB hard-disk image, hashing it for
  the external-change check and decoding a ShrinkIt archive that expands to 64
  MiB used to hold the whole window. `CatalogOpenJob`
  (`src/diskcommander/CatalogOpenJob.h`) does that on a thread of its own
  (through `guardedThread`), into a catalog no one else sees, and the pane
  swaps it in on the UI thread; meanwhile the pane says "Opening…" with a
  Cancel button. Opening something else, a host folder, Cancel or closing the
  window drops the result; the folder pane, favourites, a mirrored pane and
  the program favourites place their directory or file once the catalog is in.
  The refresh after an edit stays synchronous (its callers read the new
  catalog on the next line), and the browser build, which has no threads,
  opens in place as before. An ambiguous CP/M directory says so: a 140 KB CP/M
  disk whose directory reads the same in two sector orders lists and reads,
  and refuses every write (`CpmDisk::open`); the catalog header now shows
  `CpmDisk::ambiguityNote()` (`DiskCatalog::warning`), in orange, before the
  user tries a write. An injected key no longer takes a held key's
  auto-repeat: a key held that typed nothing (a ][+ Delete, AZERTY's `²`, a
  dead key) took the auto-repeat of the next character injected while it was
  down — the on-screen keyboard's, a gamepad button's, the kiosk band's —
  which then repeated until that key came up. A key now says where its
  character came from (`pom2::KeySource`, `Keyboard::queueKey`): only the held
  key's own character arms the repeat. The `.pom2rec` Key entry carries the
  source in its unused `b` field; every older recording has 0 there, the old
  meaning, and replays bit-identically. Pinned by `disk_archive`
  (`testCatalogOpenJob`), the portable `diskcommander_smoke`, `paste_smoke`
  and `input_recording` (`testInjectedKeyArmsNoRepeat`; the before-case
  reproduced on the old `Keyboard.cpp`).
- **libretro, CI and accelerators.** libretro netplay with and without
  `ssi263a.bin`: the SSI263's snapshot carries the recorded voice's playback
  cursor (run-ahead and rollbacks restore a state every frame and must replay
  the same speech), and only the recorded voice moved it, so a state saved
  with the chip-model voice (the parameter ROM present) or the formant voice
  differed from one saved with the recordings, and two players with different
  `system/pom2` folders disagreed. Every voice now walks that cursor
  (`Ssi263::renderRecorded`, no output), so the bytes do not depend on the
  voice; the layout is unchanged. No libretro firmware entry is required any
  more: `pom2_libretro.info` marked the //e Enhanced ROMs required, so
  RetroArch's "check for missing firmware" refused a user with only ][+ or //c
  ROMs although the Automatic machine runs them, and RetroArch has no "any one
  of several" (`core_info.c` reads `firmwareN_opt` per file);
  `check_version_strings.sh` now checks that `firmware_count`, the entries and
  their optional flags agree. The core's ~100 `u8path` / `u8string` calls
  (which throw on Windows on text that is not UTF-8 or on a lone surrogate) go
  through `pom2::fsPath` / `pom2::utf8`, and `check_utf8_paths.sh` refuses
  them in `libretro/` as in `src/`. The Zip Chip fits a plain //c, as its
  manuals document ([B] 1987 manual pp. 9-11, ZIP CHIP II manual p. 11):
  `Memory::activeAccel` decodes it there and `Core::setAccelerator` takes it
  (the FASTChip stays refused). Its registers sit where the //c's IOU decodes
  `$C058-$C05F`; locked, every access is the motherboard's (manual p. 24), the
  model the //c Plus already runs on the same IOU. Pinned by
  `ssi263_voice_state`, `zip_chip_iic_boot` (the //c ROM boots DOS 3.3 with
  the chip at 4 MHz, then a guest unlocks it, reads its `$C05C` mask and sets
  2 MHz) and `pom2_core_harness`.

## 2026-12-22 — Bug hunt, third round: ten slices, and the editors' display fix

Report: [docs/audits/bug-hunt-2026-12-22.md](docs/audits/bug-hunt-2026-12-22.md).

- **The Paint and Text editors no longer change what the Apple II screen
  shows.** Reported by Grouik on 2026-12-22. Picking a page or a mode
  (HGR/HGR2/GR/DHGR/DLGR, TEXT/TEXT2, 40/80 columns, or a sprite sent from the
  Sprite editor) wrote TEXT, MIXED, PAGE2, 80STORE, LORES/HIRES, 80COL and AN3
  on the running machine. A program that rewrites its switches every frame
  (a demo's title) took them back at once; one that sets its mode once kept the
  editor's mode on the Apple II Screen and read the editor's switches back at
  $C018-$C01F. It looked intermittent because only the switches the program
  rewrote came back. Every pick was also a change by hand, so it ended any
  input recording. A pick now only edits the page. The opt-in "Keep this page
  on screen" is the one way to show it: it writes only the switches that
  differ, and letting go (untick, the window hidden or closed) puts back what
  the program last set, not the screen as it was when the hold was armed. A
  reset or a load writes nothing. Pinned by `paint_editor_display` (new),
  `page_monitor_policy` and `paint_ui_probe`.
- **Sessions, snapshots and rewind.** A session that carries breakpoints is
  now applied with the machine held from before the swap until its breakpoints
  are in: a running machine used to run the restored program for at least one
  chunk (over HTTP a whole UI frame, while the load waited for the Debugger
  window) with none of the session's breakpoints, or with the old program's
  still armed. Every disk `--session-reopen-disks` puts back is now named
  before the machine runs on it, since the path comes from the session and the
  file becomes a writable mount. The Sound/Speech I's SC-01A phoneme ROM now
  travels in its session identity (`03` + 512 bytes; `03 00` for a card with
  none): the phoneme lengths come from that ROM, and a card rebuilt on a
  computer without `roms/sc01a.bin` (the browser never ships one) ended every
  phoneme one tick after its strobe, so the guest ran on another timeline
  after the load; a session saved before, `03` alone, still loads and takes
  the local dump as it did. The beam-clock section's CPU anchor must not lie
  past the blob's cycle counter, and the cycles since it times the ratio must
  stay below 2^63: a crafted file broke either rule and sent the beam's
  arithmetic to an out-of-range double-to-integer cast (undefined behaviour)
  at the first instruction; no capture writes one (`snapshot_preflight`).
  Session loads that rebuild the machine now refuse a slot plan the machine
  could not hold (a //c IOU mouse in a //e, a Phasor in a //c's modem port, a
  Videoterm on a //e…): the identity check compared the rebuilt machine with
  the very record it was built from, so a crafted file got whatever machine it
  named. The rules are Slot Config's; an empty slot is always accepted
  (`session_machine`). A sparse block record, a Liron, DAN ][ or SCSI card's
  bays included, is budgeted from its header before its image is allocated, so
  a crafted 14-byte record can no longer allocate 32 MiB past the 128 MiB
  media cap before it is refused. Step Back after leaving a rewind scrub with
  the toolbar Play or a Step: a rewind seek restores a frame's state but not
  its keyboard or pointer, so the Rewind panel's own resume puts a replay
  barrier on that frame. The other ways out of a scrub (the toolbar Play,
  Machine ▸ Run, the palette, the kiosk menu, a Step) went through the queued
  cut, which truncated the ring but set no barrier: a later Step Back replayed
  from the frame with the input it had recorded, and was given up blaming
  "host time or a timer's phase" instead of refusing with the right reason.
  `applyPendingRewindCutLocked` now rebases the barriers as
  `rewindEndAndResume` does (`rewind_transport` case 12). The zlib reader's
  comments now cite RFC 1950 § 8.2 for the 5552-byte Adler-32 chunk and state
  the declared-window check that puff and zlib's default build do not make.
- **Block storage, SCSI, ProFile, DAN ][ and the ProDOS host folder.** The
  block autosave waited one second before its first save only: after that, a
  success left a deadline already past when the guest next wrote, so the first
  block of a ProDOS SAVE was committed alone and the rest a commit later. A
  success now re-arms the wait (`block_autosave`). The emulated ATA drive
  answered EXECUTE DEVICE DIAGNOSTIC with Error `$00`, which ATA-2 Table 11
  reads as "device 0 failed"; it now reports `$01` and the post-reset taskfile
  (`ata_block_device`). The Apple SCSI card's slot RESET resets the card's
  bank latch and the NCR 5380 again, and no longer the SCSI bus. A RESET in
  the middle of a write leaves the target busy, and the driver's next call
  completes the block with what follows, as the ROM does ($CCC7-$CCDA). The
  5380's datasheet says its RESET pin "does not create an SCSI bus reset"
  (SP-1051 § 9.1), MAME resets the chip alone, and a traced schematic of the
  card wires the chip's RST pin to the SCSI connector only. A power cycle
  still resets the bus, so the drives restart with the machine. The 12-12
  entry that moved the bus reset to RESET is reversed (an owner decision). On
  the NCR 5380, setting ASSERT RST (bit 7 of the initiator command register)
  now resets the chip's other registers, keeping only the interrupt latch and
  the bit itself, as the datasheet says (SP-1051 p. 12); the mode, target
  command and other bits used to survive it. The Apple ProFile answers a write
  ($01) with $03 and a write/verify ($02) with $04, as Apple's protocol
  document lists them; both were $04. A reply other than $55 now drops the
  drive back to "get a command" and sets the NAK status bit until the next
  $55, as the document says and as the card's ROM expects (it starts over at
  $01 after an $AA, and closes its $FF exchange with no $55); the drive used
  to offer the same state again (an owner decision). A block past the end
  reports "block number invalid" (status byte 3 bit 6), the spare table
  carries its 32 spare sectors and its FF FF FF delimiters, and a write no
  longer saves the image file from inside the slot access, under the machine
  lock: the card saves when it goes. The DAN ]['s port C reads the 8255's
  INTE1 and INTE2 flags (bits 6 and 4) in mode 2, as the datasheet's status
  word shows; they read 0 before, whatever the bit set/reset words had set. In
  the ProDOS host folder, a link to a FIFO no longer hangs every block save:
  `hostSpecialFile` read a symbolic link itself (`symlink_status`), so a
  served text file replaced on the host by a link to a FIFO passed the
  special-file guard, and with text conversion on the write-back opened the
  FIFO to look at its line endings — an open that waits for a writer, inside
  the commit every block image waits behind. The guard now follows links
  (`fs::status`), and the text probe opens only a regular file. And
  `uniqueName` gave up after `.999` by returning the base name again, so the
  thousand-and-first host file of one ProDOS spelling entered the directory
  under a name a sibling already held: the guest could reach only the first,
  and the write-back's name→source replay folded them onto one host file. Such
  an entry is now skipped and counted (`no free ProDOS name (1000 alike)`);
  pinned by `prodos_decode_safety` (POSIX) and `prodos_host_sync`. Citations
  corrected against their sources: the ATA-1 Error register is § 7.2.9 (not §
  9.1), IDNF is ATA-2 § 6.2.8, the CFFA's MAME lines are pinned at mame0289,
  `$CnFE` bits 5-4 are the volume count minus one (ProDOS 8 TN #21), the
  subdirectory header's `$75` comes from Beneath Apple ProDOS, not the TRM
  (which calls the bytes only "reserved"), ProDOS 8 Technical Note #30 is
  "Sparse Station", and `$C8` is FON.
- **ADTPro Server, its cassette link and the serial port.** A disk image
  dropped on the ADTPro Server window was copied with `copy_file`, and a
  failed copy was followed by a `remove()` of the destination: on macOS's and
  Windows' case-insensitive volumes a name that differed only by the case of
  an accented letter, or by Unicode normalisation, was not seen as taken by
  the window's ASCII-only look, the copy failed on the existing file — and the
  existing file, the user's disk, was deleted. The copy is now an exclusive
  publish that never touches a file it did not create
  (`copyDiskIntoAdtFolder`, `AdtBootstrap.h`; pinned by `adt_engine`). The
  window told the user to press F12 to get a clean machine for Speediboot; F12
  is POM2's hard reset, which keeps RAM, so the ROM warm-starts whatever was
  loaded — it now says to cold-boot, and that Speediboot needs 115200
  (ADTPro's loader hard-codes it). `pom2_adt wav --file --load` accepted a
  load reaching $C000 and up, where the Monitor's R writes soft switches, and
  a Put named after a folder in the disk folder was ACKed to the end and then
  failed. On the cassette link, the host output (`AudioLineOutput`) only
  counted as lost on a "stopped" notice, so a driver that simply stopped
  calling back left `AdtAudioLink` playing, deaf to the Apple, with no error:
  the output now watches its callbacks for 2 s as the capture side always did,
  and the link itself ends with an error when its queue has not gone down for
  2 s while it plays — the one guard a test can reach without a sound card
  (`adt_audio`). `adtaudio::parseWav` stepped to `body + size` without
  checking the size, which wraps on a 32-bit `size_t` (the browser build) back
  into the file and loops; a chunk larger than the file now ends the walk
  (`adt_audio_codec`). The capture ring is sized at the device's real rate
  after `ma_device_init`, as the output's already was (it held 16 s at 48 kHz,
  not the 4 it says), and the cassette comments now cite the page images of
  the Reference Manual (pp. 47, 103, 165, 169) and Gayler's Fig. 7-7 (p. 94)
  and p. 96. Opening a serial port no longer passes through the ESP32 reset
  state. The host's driver raises DTR and RTS at the open, and
  `SerialPort::open` then lowered DTR first: for a moment "DTR off, RTS on",
  which on a FujiNet's auto-reset circuit holds EN low — a reset ([D] esptool
  v4.8.1 `reset.py:98-99`). POSIX now clears both lines in one `TIOCMBIC`;
  Windows lowers RTS in a `SetCommState` of its own before DTR, because the
  reference serial driver applies a DCB's DTR setting first. The ADTPro
  Server's cable list on Linux no longer opens every `/dev/ttyS*` (each open
  raised the lines of a real port): sysfs `type` says which have a UART. On
  Windows a COM name stored without its NUL keeps its last character, and one
  over-long registry value no longer ends the port scan. A file another POM2
  serves is seen through any spelling: its "served" lock is taken on the
  image's canonical form too, but only the name given was asked for (with
  ".pom2-served" appended, a name no canonical form resolves), so a mount
  through another symbolic link, or in another case on a case-insensitive
  volume, passed. The ADTPro Server's own claim did not ask for that lock at
  all, and a settings restore put a served file back into its drive; both
  refuse it now (`AdtVolumeClaim::claim`, `dropDuplicateMounts`).
- **Disk Commander: what a downloaded archive may cost, where its files may
  land, legacy catalogs and previews.** A BinSCII text matched each segment to
  its file by a linear search and had no file cap: 32 000 one-segment files
  took 9 s on the UI thread (0.3 s now), and a 64 MiB text would have taken
  minutes; files are found through an index and a text of more than 65 536
  files is refused. Archive members and legacy entries were read by a linear
  search too, so Verify, Find contents, Compare and Copy were quadratic on a
  big archive (16 000 members: 10 s, now 0.3 s); each view keeps an index.
  Extract and Save as could replace a volume the ADTPro server of ANOTHER POM2
  process serves (their guard asked only the drives and this process's
  server), Save as PNG to a typed path checked for an existing file and then
  wrote with replace, and a chain of one-disk `.sdk` archives held 64 MiB a
  level: one guard (`CommanderMediaGuard.h`), an exclusive publish
  (`writeRgbaPng(…, replace)`), and one 64 MiB expansion budget shared by
  every level. `pom2_dos33`, `pom2_prodos`, `pom2_cpm` and `pom2_disk` print a
  guest name's control bytes as `?` (a crafted catalog name could send escape
  sequences to the terminal), and the Disk Commander's suggested host names
  lose control characters, `<>"|?*` and Windows device names
  (`GuestNameText.h`). The legacy catalogs list what is there instead of
  refusing the disk. An Infocom story disk whose header and dictionary agree
  under several sector orders was refused; the first order that verifies,
  plain first, is now kept, as Casso does (the additive checksum cannot tell
  apart orders that agree on the last track's sectors). An Apple Pascal volume
  whose end-of-volume lies past the image (Wizardry IV says 2048 on 280
  blocks) opens, a damaged directory entry is listed as "(entry N)" and the
  scan goes on, and adding a file is bounded by the image and refused on a
  damaged directory or for an empty file (dlastbyte is 1..512, Apple II Pascal
  1.3 manual p. IV-15). A name with a
  control character, $7F or '/' is shown with '?' (RDOS, Gutenberg, Pascal),
  and Gutenberg files that together outgrow the disk are listed readable up to
  16 disks' worth, unreadable past it. The Disk Inspector's ProDOS block map
  reads a block past a 5.25" image as none. Previews: a 256-colour DreamGrafix
  picture unpacks to 33 280 bytes (the screen and 512 unused bytes, CiderPress
  II @ v1.2.0); POM2 stopped at 32 768 and refused every file whose LZW string
  ran across that offset, which real streams do. An Apple Preferred Format
  line one byte short (images with an odd number of dots) now repeats its last
  byte instead of refusing the picture. AppleWorks word processor: a tab fill
  ($17) is one column, not a whole tab stop, so tabbed lines no longer spread
  across the page; the first line record is skipped whenever SFMinVers is
  non-zero (File Type Note $1A), not only for 30; AppleWorks 5's inverse
  letters show as letters and MouseText as `?`. The Bank Street / Papyrus /
  Epistole reader no longer hands control bytes (an inverse $81..$9F) on to
  the preview text.
- **3.5" drives, the IWM and the //c Plus MIG.** Dropping a drive's /ENBL now
  stops its motor and points its head toward the center, as Apple's 800K drive
  specification says (ERS 699-0452-A § 3.2.2-3.2.4.3). The //c Plus firmware
  relies on it — it strobes MotorOff only to eject — so a //c Plus drive used
  to spin for good after its first access, sound and Disk Inspector included.
  A drive that is not enabled no longer takes a command strobe either (a Liron
  bay ejected or stepped with the other). This supersedes the morning's
  "direction survives a warm reset": the drive has no RESET line, but the
  reset drops its enable. The IWM's asynchronous data latch clears 14 FCLK
  after a data read only (IWM spec rev 19 p. 3), not after any access; the
  slow 8 MHz read window is the spec's 32 ticks, not 36. On the //c Plus MIG,
  each control answers its whole 32-byte block (the chip has no A0-A4 pins,
  IIc Technical Reference Table 11-15).
- **The machine skeleton: the CPU worker, the CFFA's firmware, paths and
  flushes, citations.** Play after the CPU worker died no longer wedges Quit.
  When the exception barrier caught a throw in the CPU worker, only `start()`
  knew how to reap the dead thread and spawn another — and no UI resume calls
  `start()`: toolbar Play, Machine ▸ Run, the palette, the kiosk menu, a Step
  and a boot store Running through `setModeGated` / `runAfterBoot`. They
  cleared the "parked" flag for a thread that no longer existed, the machine
  sat still, and the next stop — a profile switch, a Slot Configuration Apply,
  a disk swap, Quit — spun for ever on the UI thread, losing every unflushed
  write. Every resume now revives the worker (`ensureWorkerThread`), and the
  park waits count a dead worker as parked (`controller_mode_races`: Play as
  `start()`, `setMode(Running)` and `requestStep(1)`). A 6502 no longer runs
  the CFFA's 65C02 firmware. The CFFA 2.0 ships a 6502 and a 65C02 build;
  traced from its boot entry, the 65C02 build executes 30 65C02-only opcodes
  (INC A, LDA (zp), JMP (abs,X), BRA, STZ, PHY/PLY), each a KIL or a
  wrong-length NOP on an NMOS core. The factory fell back to it on a 6502 when
  the 6502 build was missing, and Machine ▸ CPU changed the CPU kind live
  without rebuilding the card. A 6502 now refuses that build with a message,
  and a live change of CPU kind with a CFFA plugged rebuilds the slots
  (`slot_card_factory`, `profile_switch`). About thirty places called
  `std::filesystem::u8path` / `u8string` directly instead of `pom2::fsPath` /
  `pom2::utf8`; on Windows `u8path` throws on text that is not UTF-8, so a
  hand-edited setting such as `hgr_paint_dir` could end the process from a
  file dialog. They go through the helpers now, the command line is converted
  the same way (a lone surrogate no longer becomes U+FFFD), two ROM path
  overrides read the wide environment, and `check_utf8_paths.sh` refuses the
  direct calls in `src/`. On macOS a plain `fsync` stops at the drive's cache
  ([B] Apple fsync(2)), so a media image is now committed with `F_FULLFSYNC`
  (falling back to `fsync`); other files keep `fsync`. The settings file is
  read through one handle (a size taken first raced a second POM2's save and
  set a good file aside), and a hand-typed UNC path `\\nas\new\disk.dsk` in
  `state.cfg` is kept as typed, because `\d` is no escape POM2 writes. The
  ProDOS host folder flushes its temp before marking it read-only (Windows
  could not flush it after), each CFFA 2.0 build is now "degraded" without the
  other in ROM Status, and three ROMs (Disk II boot PROM, both mouse-card
  dumps) carry MAME's CRC. Slot bus and profile citations were re-read on
  their sources: the DMA priority chain is no longer "POM2's convention" —
  Sather, *Understanding the Apple II* p. 4-14, says the lowest slot has
  priority, which is what `SlotBus::dmaClaimant` does (the IIe Technical
  Reference's p. 147 dissent is recorded). Apple IIc Tech Note #7 now backs
  the //c ROM facts (the mouse moved to slot 7 with ROM 3; the //c Plus ships
  ROM 5; ROM 255 cannot use a UniDisk 3.5), the Super Serial Card latch is on
  p. 46 of the 1981 manual, and the Mockingboard 4c's sound chips are
  AY-3-8912s.
- **TransWarp and the Z80 cards.** Only a power-up activates the TransWarp. A
  Ctrl-Reset used to revive a TransWarp that `$C074 = 3` had switched off,
  cover the Apple ROM with the card's firmware again and run it. That firmware
  is power-up only: it overwrites `$1000-$1FFF` and the language card and
  zeroes the power-up byte, so every Ctrl-Reset rebooted the machine. AE's
  manual (pp. 6-7) and Apple Assembly Line (March 1986) both say only a power
  cycle turns the card back on, so the RESET line now leaves it as it is;
  MAME's `reset_from_bus`, which re-enables on any reset, is no longer
  followed there. Also: the SoftCard II's call decoder starts lost when the
  OS-call trace is switched on (it used to print a call made of the tail of
  one it had not seen), and the BDOS trace names functions 7 and 8 for CP/M
  2.2 too (Get / Set I/O Byte, with E) and prints function 37's drive vector.
- **Audio: DC filters that stop at zero, the WAV size limit, the cassette
  counter, music formats.** After any sound, the 20 Hz high-pass on every AY
  card, the A.L.F. and the AY Keyboard (`ay::DcBlocker`), and the speaker's
  own DC blocker, never came back to 0: the rounded recursion locked into a
  zero-input limit cycle among subnormal numbers (about 6e-43 in float, 5e-322
  in double) and stayed there for the rest of the session. It was inaudible,
  but on x86 every arithmetic operation on a subnormal costs about a hundred
  cycles, on every sample of every card and in the realtime callback, for as
  long as POM2 ran. Both filters now flush their output to zero below 1e-30,
  about 25 decades below the smallest AY step; no rendered value above that
  changes. Pinned by `mockingboard_audio_quality` and `speaker_audio_quality`
  (which fails without the fix: 3612 subnormal samples and a 5.3e-322 state
  after 60 s). A WAV recording kept writing past 4 GiB (6 h 12 min of 48 kHz
  stereo), where its 32-bit header could no longer name the data: the file
  grew with audio no reader plays and the save looked normal. The writer now
  stops at the limit and the close says only the first part was kept
  (`ay_music_export`). The cassette deck's counter and reels counted the UI's
  frame time while PLAY or REC was down: they turned while the machine was
  paused, ran at x1 while the speed menu played the tape at x4, and counted
  during a FF that moves no program tape. They now read the tape's position,
  which follows the machine's time like every peripheral (`cassette_hostile`).
  AY Keyboard and music capture: a VGM's length is now the sum of its own
  waits. A header total ($18) larger than the stream made a looping tune play
  up to 27 hours of silence before its loop; VGMPlay jumps to the loop at the
  end-of-data command and replaces a total that disagrees, and so does POM2
  now (with a note). A PT3 using Vortex Tracker's NATURAL note table 4 played
  with the ProTracker table; it now plays its own, the 96 periods zxtune and
  Vortex Tracker carry. A YM saved from the Recording panel keeps only the
  first AY, which the buttons and the status line now say, and its R7 drops
  the two I/O-direction bits as Leonard's YM6 frame table asks. Comments
  corrected against their sources: the MAME pin for the R13 restart, the skip
  counter's type in Volutar's port, the ST-Sound line range, the PT3 offsets
  cited to the v3.7x format document, and LHa for UNIX's space-filled history,
  which raises the -lh5- [F]. The cassette comments now cite Sather's
  *Understanding the Apple II* pp. 7-11/7-12 and the 1979 Reference Manual p.
  103 read on the page images, the RIFF 1991 specification and Microsoft's
  sub-format GUID page; the Monitor's cassette write is `LDY $C020` (not
  `BIT`), and the 770 Hz tone is the header, not the sync. Sather and Gayler
  disagree on the input comparator's band (about 0.3 V against about 100 mV):
  both are written down.
- **User input, help, layouts and menus.** A gamepad fired the opposite
  buttons in the browser: the desktop maps Circle to PB0 and Cross to PB1,
  while the browser fired the W3C layout's raw buttons 0 and 1 (Cross on PB0)
  and its D-pad and Square/Triangle typed nothing; both builds now go through
  one rule, `JoystickInput::playFromPad` ([B] W3C Gamepad, Standard Gamepad
  table). On a ][ / ][+, Ctrl+Shift+M, N and P now type GS, RS and NUL ($1D,
  $1E, $00) as the 1979 Apple II Reference Manual's Table 2 gives them (p. 7,
  page image), from the host keys and the on-screen keyboard; they typed $0D,
  $0E and $10. The F1 help's Memory Viewer section never appeared (it looked
  for "Memory Viewer", the windows are "Memory viewer"); the match is now a
  pure function, `ShortcutHelpSection.h`, pinned by `shortcut_help`. The Help,
  the Welcome text and the README now say that the Debugger and the other
  developer tools appear with View ▸ Advanced tools. A personal layout whose
  dock text held a node line ImGui skips (`Parent=0`, `Window=0`, a root
  without `Pos` and `Size`, as a file cut inside its last line leaves) kept a
  window docked into that node, and loading it between frames dereferenced a
  null node in a release build: `dockTreeIsSound` and `dropDanglingDockIds`
  now share one reader, `readDockLine`, that accepts exactly what
  `DockSettingsHandler_ReadLine` accepts (`user_layouts`). The Card Monitor
  had no menu row (palette only) and is now in Display; a scan test,
  `panel_menu_rows`, fails on any catalogued panel no menu draws. The Premium
  SoftCard //e toggle, and the Abstraction Levels swaps, rebuilt the machine
  and silently threw away Slot Configuration's staged edits: the menu row and
  the palette command are greyed while edits are staged, and every rebuild
  path through `applyFirmwareToggle` / `swapSlotCardVariant` refuses with a
  status line (`card_shortcut_menu`). The Mini-Apple II resize and a personal
  layout's window size now go through the screen fit (`WindowFit.h`), a layout
  chosen on a //c now decides whether Slot Configuration reopens on the next
  slotted machine, the ADTPro Server is in Tools whether Advanced tools is on
  or not (owner's ruling), and the 3.5" panel's menu label names the //c
  Plus's Sony drives it actually shows, the HDV and Le Chat Mauve rows the
  slot of the card they show.
- **Build, CI, libretro and third-party notices.** The SDK's
  `setAccelerator(FastChip)` accepted a `Custom` machine without //e memory
  (the libretro core's ][+ with a 65C02) and reported the chip fitted, while
  `Memory` never decodes a FASTChip there: the refusal now follows the memory,
  not the machine's name (`pom2_core_harness`). The software-GL job and the
  TSan leg could pass with a renamed test silently missing: both now pass
  `--no-tests=error` and check that the expected number of tests ran. The
  libretro workflow ignored changes under `third_party/`, which the core
  compiles (`src/Mea8000.cpp` includes the Porte Parole engine).
  `docs/backlog/release.md` no longer claims that a green CI proves the ROM
  archive complete — no job reads `pom2_firm.zip`; it says how to list its
  members without a download. In the libretro core, one disk in both drives
  had two writers after a state restore: Disc Control can put drive 1's disk
  in drive 2, and drive 2 then ran detached, because drive 1 holds the copy's
  lock, but the state still marked it writable, so a restore handed drive 2
  drive 1's lease and both drives autosaved into the same private copy (whose
  own stamp check then diverted one of them to a `.guest-` file). The drive
  that did not take the copy now says so in its state, and a restore of an
  older state brings such a drive 2 back detached
  (`pom2_libretro_disk_persistence`: a one-disk playlist, a state round trip,
  a DOS `SAVE ,D2`, the copy unchanged). The frameskip's audio latency is sent
  from retro_run only: libretro.h allows
  RETRO_ENVIRONMENT_SET_MINIMUM_AUDIO_LATENCY "only from within retro_run()",
  and the core sent it from retro_load_game, an option change and
  retro_unload_game; the request is now recorded and sent at the next
  retro_run, and dropped at unload (`pom2_libretro_abi`). The core options
  also forgot which options they had hidden when a statically linked frontend
  registered them again, so the new menu showed every option; that memory is
  now reset at each registration (`libretro_core_options`). Third-party
  notices are now true and complete: THIRD-PARTY.md said MAME's code came
  under GPL-2.0-or-later, the floppy samples under BSD-3-Clause and AppleWin's
  SSI263 phonemes under the LGPL; read at the source, 72 of the 73 MAME files
  POM2 cites are BSD-3-Clause (`cs8900a.cpp` is GPL-2.0-or-later), MAME's
  `samples/` folder is CC0 1.0, and `SSI263Phonemes.h` has no header, so
  AppleWin's GPL-2.0-or-later. A binary package must carry the BSD and MIT
  notices, so THIRD-PARTY.md now has a Notices section (MAME, Dear ImGui,
  web-a2e, libslirp 4.7.0, Emscripten) and `check_package_docs.sh` fails a
  package whose copy lost one; izapple2 and the GSport ImageWriter got their
  rows, and the Speediboot files are named for what they are (ProDOS 8 2.4.2
  and Apple's BASIC.SYSTEM 1.6, not ADTPro's GPL code). CI moved off Node 20:
  the artifact, cache, Pages and emsdk actions moved to their Node 24 majors
  (setup-emsdk to its new home, emscripten-core), each pinned by the commit
  its tag names.

## 2026-12-22 — Zip Chip speed register, SmartPort departed units, two source questions closed

- SmartPort: the error for a unit that left the chain is now the firmware's
  where the firmware gives one. The real Liron EPROM, run in
  `smartport_liron_parity`, answers `$28` at once for a number past its INIT
  count. For a number inside the count that nobody answers, it retries 3000
  times, rescans the chain and re-sends the call to the last drive left, so a
  READ returns that drive's block and a WRITE writes its disk; with no drive
  left it returns `$06` BUSERR. The HLE SmartPort card now answers `$06` (and
  renumbers as empty) when no drive is left, and `$28` for every command past
  the count, OPEN and CLOSE included (they were `$01`). Where drives remain it
  keeps `$28` instead of copying a redirection that would write the wrong
  disk; both sides are pinned in the test. The `$11` seen before comes from
  POM2's bus responder for HDV units, not from the firmware.

- The Zip Chip now honours its speed register `$C05D`, which POM2 (like MAME)
  ignored at a fixed 4 MHz. The ZIP CHIP Instruction Manual gives both the bit
  meanings (Table 2, p. 19: Clk2/3 … Clk5/6, Clk/2, Clk/4) and the resulting
  speeds (Table 3, p. 23), from 0.6667 to 4.0000 MHz; POM2 computes them from
  the bits and the test checks every printed row. Table 3 omits `$80-$83`;
  POM2 runs them at Clk/4 = 1.0000 MHz, the reading that also squares the
  manual's "twenty speeds" with its "eighteen", marked unverified. Slow-down
  windows run at the Apple's own speed even when the set speed is below it
  (manual p. 21). The snapshot blob is version 2 once a speed is set and stays
  version 1 (the 1.3.3 layout) while `$C05D` is `$00`. The //c Plus ROM writes
  `$00` there at reset, so it stays at 4 MHz.
- The IWM keeps the 7M crystal's time when the CPU runs below the stock clock
  as well as above it. With `$C05D` honoured, a //c Plus or a //e Zip can run
  at 0.6667 MHz, and the IWM only corrected a CPU faster than the crystal: its
  clock then moved at the CPU's rate, the 1 s drive-disable delay lasted 1.5 s,
  and it lost step with the Disk II's motor clock. A Liron's private IWM did
  the same through its `cpuHz_ > stockHz_` gate (a FASTChip under 1 MHz
  already hit it). The crystal's lead is a new optional IWM snapshot tail,
  written only while non-zero, so states that never use a below-stock speed
  remain readable by 1.3.3.
- The Apple IIc Technical Reference's tables give RdIOUDis (`$C07E`) as
  "(1 = off)" and, before the 1989 edition, RdDHiRes (`$C07F`) as "(1 = on)".
  Both are errata: the //c ROM's self-test and its `$F3CB` double lo-res
  routine expect bit 7 = 1 with IOUDIS on and with double hi-res off, as POM2
  and MAME read them. The read site now says so with its sources, and
  `iic_ioudis_dhgr` runs the ROM's own `$F3CB` reader, so that nobody
  "corrects" POM2 from the tables.
- The Pascal area (storage type `$4`) rule is now sourced from the Apple II
  Pascal ProFile Manager Manual as well as Tech Note #25: PPM builds the area
  down from the end of the disk. Whether it always ends on the last block
  after an expansion or a Krunch is stated nowhere, and none of the 39 ProDOS
  volumes surveyed holds a Pascal area, so no write check was added: it could
  refuse volumes nobody has tested.

## 2026-12-22 — The Zip Chip works in an Apple ][ and ][+

Its 1987 manual sells it for the Apple // Plus and gives the installation
(pp. 1, 5), and the ZIP CHIP II manual names the II and II+ on its cover; POM2
decoded it only with //e memory, so a ][+ with the chip ticked stayed at
1 MHz. `Memory::activeAccel` now decodes a part that `fitsAppleII` there (a
bool read when the part is seated: the RAM path is untouched and the bench
hashes do not move), and both ][ / ][+ resets reset the chip as a //e's do.
The chip is a 65C02, so while it is decoded a ][, a ][+ or an unenhanced //e
runs 65C02 code (`M6502::setSocketCmos`, a second source beside the
TransWarp's; the machine's own CPU setting does not change) — the unenhanced
//e used to keep NMOS dispatch under a Zip. The FASTChip //e stays a //e
part, as a2heaven's guide says: greyed on a ][ / ][+ and refused there by
`Core::setAccelerator`. No format change; a ][+ session saved with the Zip
ticked (inert until now) loads accelerated and on a 65C02. No measurement of
a Zip in a real ][+ was found: the evidence is the manufacturer's manuals.

## 2026-12-22 — Bug hunt, second round: code and sources checked against the documents

- **Networking and the control server.** A Uthernet II restored from a session
  ignored `uthernet_slirp_restricted`: the load wired the card with the host's
  sockets and resolver, and `configureUthernetII` could only add them, so a
  restricted user who loaded a session got host TCP/UDP and DNS back, and the
  saved UDP and LISTEN sockets reopened; the setting now works both ways
  (`setW5100HostAccess`). The guest fences refused 169.254/16 "for the cloud
  metadata neighbours", but Alibaba serves metadata at 100.100.100.200 and
  Google and Oracle, on IPv6-only instances, at fd20:ce::254 and
  fd00:c1::a9fe:a9fe; all five fence lists now refuse them (AWS's
  fd00:ec2::254 already was), the /32 only. In restricted mode the built-in
  NAT still relayed DNS, a two-way channel that libslirp's restricted mode
  drops (src/udp.c:166-168 @ v4.9.6), and now does not. The AI control server
  counted every refusal toward its 429 brake, and Safari does not treat
  `localhost.` as trustworthy, so `<img src="http://localhost.:6503/status">`
  on any page arrived with no Origin and no Sec-Fetch-* and kept a
  token-configured agent locked out; only a refusal that carried
  `X-POM2-Token` counts now. Its framing refusals now say why (411 for a
  chunked or length-less body, 400 for two Host lines or obs-fold), every 405
  carries `Allow` (RFC 9110 § 15.5.6), and clients are closed gracefully,
  because Microsoft documents that an SO_EXCLUSIVEADDRUSE listener cannot be
  re-bound while a connection it accepted is still active (not yet verified on
  Windows). A disk URL's redirects were followed by curl to any host, so a
  hostile server could aim POM2's own curl at its AI server; POM2 now follows
  each hop itself, refuses local hosts and pins each resolved name with
  `--resolve`. The FujiNet relay's MODEM fence failed open when a peer
  connected between the card's check and the link's own, and for a unit whose
  DIB went unread. TNFS over TCP did not wait for the 4-byte position a
  version 1.2 server adds to an LSEEK reply. Archive URLs were capped at 34
  MiB, unlike the same archive on disk. The built-in DHCP acknowledged an
  INIT-REBOOT for an address it never leased; RFC 2131 § 4.3.2 asks for a NAK.
  Three W5100 warnings were logged on every OPEN, on the CPU thread under the
  state lock. On the Uthernet I, a frame the ISQ had announced was lost across
  a rewind (the flag now rides rewind blob v3, and older sessions still load).
  Its RxEvent reported IndividualAdr, Broadcast or IAHash without RxOK and
  their RxCTL enables (DS271F5 §4.4.7), which IP65's `and #$0D` poll reads as
  a good frame. Its PacketPage pointer kept a written bit E, and its ISQ
  cleared TxEvent and BufEvent even when their interrupt enables were off
  (DS271F5 §5.1).
- **Printers.** Print screen no longer prints upside down after a program
  left the ImageWriter in reverse feed (`ESC r`): every band's line feed ran
  backward. It no longer loses the right side of the picture after a program
  set a left margin: the carriage still stops eight inches from home. The
  dump now feeds forward, starts at home, and gives back the reverse feed and
  the margin at its end. A Diablo 630 VMI of zero stops paper motion, as
  Diablo's manual says, and the Grappler+'s eighth printer setting is named
  for what it is, Letter Quality / Transparent Mode.
- **Z8530 SCC.** The chip comes out of a hardware reset with local loopback
  on (WR14 = `$30`), as both revisions of Zilog's manual give it. POM2 had
  followed AMD's second-source manual, whose reset table also disagrees with
  its own figure; Apple's Workstation Card firmware turns loopback off, as a
  test now checks.
- **Echo+.** The TMS5220 no longer answers `$FF` to the first status read
  after an utterance: a Read Byte held while the chip talked survived a later
  command.
- **Video.** On an E-Z Color, flipping the VDP's 4K/16K bit (R1 bit 7) moved
  video RAM the wrong way: a byte written at `$1234` in 4K mode ended at
  `$0934` instead of `$0474`. openMSX's two branch comments are swapped, and
  POM2 had followed the comments, not the code, on which openMSX and meisei
  agree. A status read now sees a frame flag that rose earlier in the same
  instruction. TMS9918 sprite cloning follows meisei's model inside the one
  sprite evaluation, so clones count for the four-per-line limit, the
  fifth-sprite flag and collisions. On a //e with a Le Chat Mauve card,
  Ctrl-Reset always clocks the card's mode latch once with 80COL off: RESET'
  clears AN3 (Sather, *Understanding the Apple IIe* p. 7-3 and Table 7.1), so
  the ROM's `$C05F` is always a rising edge; before, a reset taken at the
  BASIC prompt left the latch alone. About sixty citations into MAME,
  AppleWin, openMSX, meisei and izapple2 were re-read at a named revision,
  and several claims rose to grade B from page images of Sather's two books,
  the Apple IIc Technical Reference and Hitachi's HD6845S data sheet.
- **Floppy formats.** POM2's own 13-sector boot PROM leaves phase 0
  energised at the hand-over, as Apple's 341-0009 does; it switched every
  phase off (the defect the 16-sector page lost on 2026-12-12), so a DOS
  3.2-era loader that steps without checking its track started from a
  released rotor. `pom2_cpm` no longer writes a CP/M disk in the wrong sector
  order: on a nearly empty disk the wrong order reads the same directory, so
  a DOS-order disk named `.po` took a `put` over the one sector of its only
  file; every order is now read, and a disk that still reads two ways refuses
  writes until `--order` or the right extension settles it. A WOZ 2.1 TRK
  record read as flux by the FLUX map and as bits by the TMAP mounts
  read-only, where a save spliced bits into the flux; growing a WOZ no longer
  reads or moves INFO+46 on a version-2 INFO; an A2R 3 solved track reaches
  the neighbouring locations its mirror distances name; a 3.5" WOZ's bit
  timing outside 8-64 falls back to 16. NuFX "bad Mac" archives split paths
  on `:` as NufxLib does, and moving a ProDOS file after a failed write no
  longer reports a false "disk full".
- **Clocks.** The No-Slot Clock (DS1216E) keeps its 12/24-hour mode and a
  written day-of-week, as its data sheet's register map says; a clock set in
  12-hour form read back in 24-hour form, and the test had pinned that wrong
  value. Older chip records still load (24-hour). The ThunderClock's
  uPD1990AC outputs the seconds' LSB on DATA OUT in Time Read (NEC data sheet
  p. 797), not MAME's toggle-on-entry.
- **The language card's reset state**, left without a primary source on
  2026-12-17, is settled by Sather's *Understanding the Apple IIe*
  pp. 5-23/5-24: a //e takes ROM-read / write-enabled / bank 2 on every
  reset, while the ][/][+ 16K card ignores RESET and takes that state at
  power-up only — what POM2 already did; `language_card_smoke` pins both.
- Citations corrected against page images: Sather page numbers misread by OCR,
  zexall's real coverage (it cannot see MEMPTR or the SCF/CCF X/Y rule), the
  Z80 NMI-under-prefix rule regraded from measurement to simulation, the
  Saturn, Slinky and ThunderClock manuals.

## 2026-12-22 — Bug hunt: five passes

Report: [docs/audits/bug-hunt-2026-12-22.md](docs/audits/bug-hunt-2026-12-22.md).

- **The window opens on the screen wherever it was placed.** The 1366x768 fix
  of 2026-12-18 fitted only the first window `main()` creates. A geometry saved
  on a bigger screen was clamped to the primary monitor's video mode, so it
  reopened half off a laptop. Leaving kiosk on a machine that never ran
  windowed put the title bar 41 pixels above the screen, where Windows gives no
  way to drag it back. Leaving kiosk after a `--kiosk` launch trusted a monitor
  that might be gone. One GLFW-free rule (`WindowFit.h`, ctest `window_fit`)
  now places every one of them.
- A ROM download that ends while kiosk is on now starts the machine (it was
  polled only below the kiosk early return). A start that fails on Windows
  with stderr going to a pipe or a file no longer raises a modal dialog; the
  reason goes to that stderr.
- **Text editor: a refused Undo is forced only by a fresh second press.** The
  rule taken from the Paint editor on 2026-12-20 came without two of its
  guards. Holding Ctrl+Z let the key's auto-repeat count as the second press,
  and the message saying why was overwritten; a pending refusal also survived
  a new edit and a page switch. Now the key does not repeat while a refusal is
  pending, and a new edit, a page switch or a machine restart clears it
  (`text_editor_keys`). The Paint editor clears it on a restart and on Save
  too. The Debugger's Watch rows give the same reason as the Breakpoints field
  when an address names no cell (`noCellReason`); they blamed A15 inversion
  for `main:E000`. The HGR fill no longer refuses an empty renderer it never
  used.
- **Super Serial Card.** The idle transmit interrupt no longer fires while a
  paced peer's full ring holds TDRE at 0: the handler took an interrupt with
  no source once per character time, and the rest of the card already refused
  it there. The 6551 character time now follows the MOS and Rockwell data
  sheets: the stop-bit bit gives one stop bit at 8 data bits with parity and
  1½ only at 5 data bits without, so 8+P+SBN is 11 bit times, not 12, and
  5+P+SBN is 9, not 8.5. WDC's W65C51N sheet, which the old code read, has no
  parity and cannot decide those cases.
- The //c's "Mockingboard 4c: YM-style readback" tick is now a change by hand:
  the guest reads it and a session carries it, so it ends an input recording
  and closes Step Back, as the VidHD and Chat Mauve panel changes do since
  2026-12-17.
- The Workstation Card under a FASTChip at 0.2 MHz was suspected of failing
  its POST (a slice of about 120 card cycles between SCC ticks). Run with the
  card's ROM, the POST passes; the 31-cycle bound in the comment had never
  been measured. The comment says so and `workstation_card_smoke` guards it.
- SmartPort: the `$06` BUSERR and re-scan for a unit whose drive left the
  chain (added the same day, above) applies only to a cable chain. An empty
  CFFA3000 answered `$06` on every call to its fixed slots and rebuilt its
  chain each time; an empty slot answers `$28` and keeps its count of 8. What
  the real board's firmware answers is unmeasured.
- Floppy saves: "the image file is gone" now means nothing is at its name (a
  dangling link included). A FIFO, a socket, a directory or a name that cannot
  be stat-ed counted as gone, so the guest's disk was renamed over a FIFO.
  They now divert to the `.guest-` sibling: a commit never replaces a file it
  does not recognise. Three tests used "a directory at the image's name" to
  make a save fail; they now replace the image's folder with a file.
- Unsaved-media notices: each take renames the notice to its own
  `<notice>.taking-<pid>-<n>` and reads every `.taking` file left by a launch
  that died mid-take. The single `.taking` name was overwritten by the next
  take, and a failed read's put-back could overwrite a newer notice, so the
  user was never told where a rescue copy went.
- 3.5" drives: a warm controller reset no longer clears the step-direction
  latch. The drive port has no RESET line, and MAME sets `m_dir` only in the
  constructor, never in `device_reset`; the earlier citation pointed at the
  constructor.

## 2026-12-21 — LaserWriter timeout

The PostScript renderer now measures elapsed time with the spooler's monotonic
clock. On a busy Mac, late wake-ups could extend a 2.5-second budget beyond
10 seconds. The regression checks both early termination and excessive delay.

## 2026-12-20 — Disk Library previews and one-click games

- Desktop users can save the current Apple II screen as a disk preview.
  Local captures take precedence over Libretro lookups, including offline.
- Welcome opens Disk Library and ROM Status. The website offers three
  playable disks with controls on the loading screen.
- Release checks exercise the extracted Windows and web ZIPs, install the
  macOS app from its DMG and compare all ten desktop disks to the repository checksums.

## 2026-12-20 — Mockingboard 4c and MEGA Audio hardware checks

- A 4c reset released into INACTIVE could suppress the next reset in the
  audio event queue. A regression test counts the actual queued edges.
- Devices → Sound on a //c offers optional YM-style readback for the
  coarse tone registers. A session preserves the board's readback choice.
- The optional MEGA Audio panel ROM can share its physical slot with
  S.A.M. or A.L.F. as well as a Mockingboard. The slot bus and session
  tests cover all three paths.

## 2026-12-20 — Auxiliary RAM diagnostics and optional MEGA Audio ROM

- Calib //e preserves the first failed AUX reading and requires two clean
  retests before enabling double modes. The start page reports recovery.
- Slot-specific MEGA Audio firmware dumps can supply the $C800 window.
  Sessions preserve the dump and the selected expansion slot.
- Paint now resolves missing characters consistently in Fit to page and
  when stamping. The UI test checks which character survived input focus.

## 2026-12-20 — Workspace, audio presets and calibration kits

- View → Advanced tools keeps the initial menus compact and preserves
  existing configurations. It leaves keyboard commands and open tools intact.
- Devices → Sound → MEGA Audio installs a pair of Mockingboards in one
  operation, optionally with ALF and SAM. The individual shortcut had
  selected the first board again when the user wanted a second.
- Paint can fit small TrueType marks above 512 px. Large sizes use bounded
  thumbnails. A page flip now preserves negative text origins.
- The calibration build packages each disk with its French instructions
  and the //e disk with its annotated guide.

## 2026-12-20 — Paint, Beam Inspector and debugger workflow

- HGR Fill reads the bits of the original page. White and blue fills now
  reach the white outlines of a title screen's lettering. Hold
  Ctrl+Z or Ctrl+Y to repeat. A changed page still needs a fresh keypress.
- Beam Inspector keeps its colour key visible. Display + HBL shows all
  65 cycles and wraps two VBL lines on each side of the display. Full VBL
  shows every blanking line. Right-click a cycle to run to it.
- File → Recent disks (insert and boot) reopens a disk from the shared
  history. Keyboard focus follows the pointer between panes while idle.
- Right-click a debugger line to assemble at its address or edit the
  instruction in place with a popup.

## 2026-12-20 — Hardware follow-up

- Apple IIc 5.25-inch IWM status now reports SENSE high when both
  drives are disabled. The selected drive still supplies the signal
  throughout the motor-off delay. Even reads with Q6 high and Q7 low
  now return status immediately after the switch takes effect.

- On the Disk II byte path, write-protect reads follow the notch through
  the motor delay and retain the last byte after timeout, even on eject.
- CFFA Run 6 limits software EEPROM writes to $C800–$C81F. The firmware
  can now mask ATA reads during writes. The mask survives Ctrl-Reset,
  rewind and session restore.
- Ctrl-Reset on a IIc clears the IWM mode, restoring the motor delay.
  On the IIc Plus the firmware's MIG reset clears the 5.25-inch copy too.
- CFFA supports CompactFlash byte transfers and reports the active
  MULTIPLE setting in IDENTIFY. The ATA core now honors the software
  reset policy for geometry, transfer width and MULTIPLE mode.
- AppleMouse II reports motion at the clamp and stops repeating serviced
  motion interrupts while stationary. The low-level card now sends the
  correct direction even on the first negative step after reset.
- Prowriter and NEC screen dumps use ESC S and the documented pitches.
  NEC proportional gaps use binary counts. Both models and the Apple
  DMP now support zero line spacing, including after a screen dump.
- Parallel card tests cover undriven status bits on the original
  Grappler and Apple PIC across all 256 video bus values.

- CMOS $5C now performs the bus reads seen in Sorbus traces. The IIc
  calibration disk reports VBL acknowledgement and enable timing, $DC
  and $FC switch reads and $5C duration on the R1 screen.
- Two write-enabled RAM cards on a ][ or ][+ now both see the store.
- UniDisk STATUS remembers the last accessed disk capacity across swaps
  and rewind. A numbered UniDisk chain ignores packets for absent units.
  The last drive answers INIT with $40. A session with remembered 400K
  geometry on the wire uses SPB4, which older builds cannot read.
- UniDisk replies carry the assigned source ID and type $81. Idle STATUS
  $05 ends in $FF. The drive CPU and spindle now share a nominal 8 MHz
  IWM timebase. The Sony 800K mechanism reports REVISED high and
  /WRPROT low when empty, matching published A2M2053 measurements.
- F12 preserves the Sony head position and disk-change latch.
- The NMOS 6502 exposes the old stack slot read on PLA, PLP and RTI.
  The 65C02 disassembler shows $DC and $FC as absolute NOPs.

Details and primary sources are in [the hardware follow-up](docs/audits/bug-hunt-2026-12-20.md#hardware-follow-up).

## 2026-12-20 — A second round, and the first one's regressions

Report: `docs/audits/bug-hunt-2026-12-20.md`. Twenty more slices, two of them
re-reading yesterday's fixes.

- **Yesterday's exclusive serial ports were never released** on Linux: a
  socat line could be opened once. Fixed the same day, with four smaller
  slips of that round.
- **A FASTChip set below 1 MHz broke rewind, Step Back, quick slots and
  sessions**: the restore refused the beam's clock ratio.
- **Apple SCSI card: a rewind into a long transfer** left the card in the
  present, and a write could commit a duplicated range.
- **Loading a snapshot taken later in time froze POM2** for seconds with a
  Mockingboard Sound I (the speech chip rendered the whole gap).
- **A FIFO in a served ProDOS folder** blocked every disk save behind it.
- **The cassette deck's Save could replace the tape just loaded** — a WAV or
  MP3 rip of a real cassette — in one click.
- **A Slot Configuration Apply lost a running Mockingboard music capture.**
- RetroArch: the save-state size no longer changes when a hard disk is
  ejected. Browser: `?preset=` with a flag takes the default.
- The PAL CPU clock gains a primary source: Sather gives both crystals, and
  POM2's 1 015 625 Hz is the hybrid oscillator's.

The points that round first left open were then closed, the hardware ones
from sources fetched for them:

- **//c**: an acknowledge of the VBL interrupt just after its edge no longer
  leaves the flag set ([B] Apple IIc Technical Reference, Technical Note #9).
- **SSI 263**: the chip model is silent at filter frequency `$FF`, as a real
  Phasor is ([A] AppleWin issue #1302); the SC-01A's voice no longer lags
  its music after MAX or the disk turbo.
- **ImageWriter II**, from its ROM: `US n`, `ESC F`, `ESC L` and `ESC ?`
  behave as the firmware does, and a print screen puts the program's line
  spacing back.
- **Keyboard**: Ctrl with a digit, Space or punctuation types that key on
  Linux and Windows too; RESET alone resets a 1977 Apple ][.
- **Mouse**: no overshoot while recording input, no jump after a card is
  plugged or the AI server moved the pointer.
- **Text editor**: Undo no longer writes over what a program put on the page.
- **SmartPort**: a disk left in a unit past the unit count can be emptied.
- A guest file named like a host entry the served folder does not serve is
  saved beside it under a suffixed name.

A third pass took what was still open:

- **Saturn 128K: the rule of 2026-11-01 is reversed.** A write to
  `$D000-$FFFF` while the card reads RAM with its writes off is no longer
  dropped: the machine's language card takes it when write-enabled. That
  rule followed MAME, whose driver carries a TODO there; Apple's Language
  Card schematic (050-0019-01, traced gate by gate) and Sather say INH' is
  pulled on a write only by a write-enabled card. [F] for the original
  Saturn, which has no published schematic.
- **741 MAME citations had no revision**; they are re-located and pinned.
  Most of the old line numbers matched no tag. The citations whose CLAIM was
  wrong are in `docs/audits/parite-citations-2026-12-20.md`.
- **AppleMouse II card (HLE)**: the clamp window, the interrupt and the
  button follow the card's 68705 firmware.
- **UniDisk 3.5**: STATUS `$05` returns A/X/Y/P where the drive's ROM puts
  them (one byte earlier), version `$00 $10`.
- **Browser**: an IndexedDB that answers after the start-up watchdog no
  longer writes the stored files over the visit; automatic resume retries a
  refused checkpoint by itself.
- **ADTPro under MAX**: the machine waits while the server reads a file for
  it, so a transfer no longer times out.
- A bare Epson MX-80 ignores `ESC 3`; a DAN ][ with its real EPROM and an
  empty bay no longer runs RAM; `uthernet_slirp_restricted` covers the
  Uthernet II's own sockets; a session with a later `DEBUGEXP` loads.

## 2026-12-20 — Bug hunt in twenty slices

Report: `docs/audits/bug-hunt-2026-12-19.md`. What a user could meet:

- **A WOZ2 disk could come back with a blank track holding another track's
  data.** A write to a quarter-track the image leaves out took a TRK record
  that another map entry still named. Seen only after the save and a remount.
- **Print screen broke later printing.** The dump ended its bands with CR LF,
  which the printer reads as "the program feeds its own lines": afterwards a
  program that sends CR alone printed every line on top of the last.
- **A garbled SmartPort packet failed the call.** The bus answered it with an
  acknowledge; a UniDisk gives none and the controller sends the packet
  again ([C] the drive's ROM, `$EAFD`).
- **A hard disk opened once from the command line could lose its writes**
  when an old `hdv_writeback=false` was still in the settings.
- **A disk dropped while the disk-swap overlay was open** started the machine
  behind it. `POST /disk` and `/eject`, a CPU or accelerator change by hand
  and `/printer-port` now end an input recording, as the other hand changes
  do.
- **A held key stopped repeating** after a rewind or a quick load.
- **Serial ports are opened for POM2 alone** on macOS and Linux, as on
  Windows: the FujiNet relay's search could take the ADTPro Server's adapter.
- **Slot Configuration stayed closed** on a //e after a quit on a //c.
- **A ProDOS disk holding a BinSCII text file** was shown as a BinSCII
  archive of one file, its catalog hidden. A small crafted ShrinkIt archive
  could take hundreds of megabytes; the Disk Commander's Rename and Delete
  now work on FAT and exFAT cards.
- The Disk Inspector's block map no longer stalls on a volume whose
  directory chains Pascal areas; the ImageWriter's identity answers are
  bounded; the A.L.F. card keeps its registers under the speed menu.
- Block images dropped under the machine lock are freed after it (the 2IMG
  path and the same-file re-read were left out of f5a2059f).

About 110 comments and doc sentences that described code no longer there
were corrected, and thirty MAME citations pinned to `mame0289`.

## 2026-12-19 — Rewind by address and earlier browser downloads

**Machine → Rewind** plots the 6502 program counter at each capture. Hover
to read its address and cycle, or drag to restore the machine. The graph
uses cycle stamps to find the selected frame even if older frames leave
the buffer while the worker stops. Enter an address or hex prefix to
highlight matching captures and step between them with Previous and Next.

The browser starts fetching the module and data while parsing the page.
The first frame sets the `pom2-ready` performance mark. The Chrome smoke
test checks that each file is requested once on a cold launch.

## 2026-12-18 — The //c comes with a Mockingboard 4c

DIX on the desktop's //c PAL stopped at its loader's "KO": it needs a
Mockingboard, and only the browser's //c had one. Every //c profile now starts
with the Mockingboard 4c on its internal connector; it answers only once a
program writes to it. Removing it in Slot Configuration is kept. An empty
connector saved by an earlier version is replaced once, because every quit on a
//c used to write it whether or not the user had chosen anything.

## 2026-12-18 — First launch: the machine starts after the ROM download

A new user who accepted the first-launch offer got 61 ROMs in a few seconds and
still had an empty screen: a sentence in ROM Status told them to pick a machine
in the menu or restart, and after a restart ROM Status opened again over the
Apple II screen. POM2 now starts the machine this install would start (an Apple
//e Enhanced PAL by default) as soon as the download ends, and puts ROM Status
away if the offer had opened it and nothing failed. An incomplete download
starts what it can and keeps its report; a running machine is never interrupted.

## 2026-12-18 — Windows: the first launch, seen for the first time in CI

No CI job had ever opened POM2's window on Windows. The published v1.3.3 zip,
started on a GitHub runner with an empty profile, showed three defects:

- **A console window came with POM2 and, on six relaunches out of six, stood in
  front of it.** POM2.exe is a console program, so Windows gives it a console;
  Windows Terminal opens it late. POM2 now asks for none (manifest) and lets go
  of one made for it alone (`HostConsole`); from a terminal nothing changes.
- **Without OpenGL 3.2, POM2 went away without a word.** It now says so in a
  dialog.
- **The first window was larger than a 1366x768 screen.** It is cut to the work
  area, on Linux and macOS too.

`tests/windows_launch_test.ps1` pins the three, in the CI and release jobs, with
Mesa's software renderer.

## 2026-12-18 — CI: the ASan nightly ran out of disk

The nightly of 2026-12-17 (issue #31) failed three tests, and the log says why
for the first: `pom2_core_sdk_consumer` could not link, `No space left on
device`, and the runner then reported 59 MB free. `storage_lock_budget` and
`floppy_autosave` failed thirteen minutes later on the files they write. The
next full run, with room on the disk, passed all 633 tests (990c55a6): the disk
was the only cause. The job starts with 86 GB free and the instrumented tree grows with
the suite (622 tests the night before, 632 that night). The ASan leg now removes
the runner image's Android, .NET, Swift, Haskell and CodeQL SDKs first (113 GB
free, measured on the runner), and the job prints the disk use after the build
and after ctest, so the next shortage shows before it looks like test failures.

The first run measured the tree: 85 GB, so the old job had about 1 GB to spare.
It then stopped before ctest, on the new disk report itself: `~/.ccache` did not
exist. That showed a second fault: the compiler cache was never kept from one
run to the next ("Cache not found" every night), because ccache 4 writes to
`~/.cache/ccache`. `CCACHE_DIR` now names the folder the cache step saves.

## 2026-12-18 — Disk contents: archives, disks inside disks, AY tunes, Save as

Disk contents reads ShrinkIt, Binary II, AppleSingle and BinSCII archives as catalogs,
from the Disk Library or from inside another catalog: **Open contents** on a
disk image or an archive found in a volume shows its files in place, read only,
and **Up** or **Close** goes back. Until now an archive on a disk had to be
extracted to the host and opened again, and a `.shk` in the Disk Library had no
View contents at all. A ShrinkIt disk archive with one disk opens as that disk.
An archive filed under a type that says nothing (a ShrinkIt archive saved as a
DOS 3.3 binary, a BinSCII post saved as text) is recognised by its bytes. A
BinSCII text may hold the segments of several posts in any order; a file still
missing some is listed with how many it has. Mac names (GS/OS, AppleSingle)
are read as Mac OS Roman. `pom2_disk inspect` and `extract` read the same
archives.

Squeeze is new (`Squeeze.h`, from the 1984 public-domain SQ/USQ sources): it
is BLU's compression inside Binary II and ShrinkIt's thread format 1, which
`NuFxArchive` used to refuse by name. USQ never checked the stored sum (`&&`
for `&`), so a mismatch is reported, not refused. No real squeezed file is in
the corpus; the test encodes its own streams, and CiderPress II's sample
`SAMPLE.BQY` (read locally, not committed) expands its two squeezed members to
the bytes of the unsqueezed copies beside them.

An AY tune found on a disk (PT3, YM, VGM, detected by content) shows its title,
author and length, and **Play in AY Keyboard** opens the AY Keyboard with it
(`AyKeysEditor::loadBytes`). A preview saves as PNG (rows repeated to keep the
shape it is shown at, never resampled), as the text it shows, or as CSV
(`PreviewExport.h`); Extract still keeps the original bytes. Pinned by
`disk_archive`.

## 2026-12-17 — //e calibration disk: the quick test says what to look at

A first run on a real //e showed that the questions were the problem. "Top"
and "below" were read as the colour strip at the top of the screen, and the
marker, a white block six lines high, left its user asking which edge to
align. The strip is now named `REFERENCE` on the picture, the choices speak
of the bars, the marker is one white scanline, and the monitor page explains
all three in English and French. The code's format is unchanged (version 3),
so older codes still decode; a marker line in one of them may be up to six
lines off. Pinned by `calibration_disk`.

The same run said `NO AUX` on a //e with a 64K card. Not reproduced, and
still open; but the test is now Apple's (two addresses `$400` apart), so a 1K
80-column card no longer passes for 64K, and a `NO AUX` shows the five bytes
it read on the start and result pages (docs/calibration_disk.md § The 64K
test). The result page opened before any test showed answers made of
uninitialised memory; it shows none.

The path through the test is shorter too: the start page says what Q does and
no longer explains the hypothesis (a tester told what to expect may see it),
the method is three numbered steps before the first picture, the marker line
stands on both sides of the bars, ESC shows the result page instead of losing
the answers, the left arrow goes from there back to the questions, and a photo
of the result page is all that is asked for. The text band lab has a help
page (`?`), and its key line and its French header fit the screen.

## 2026-12-17 — Doc ↔ code coherence pass, the Workstation Card's clock, four storage bugs

Ten more read-only reviewers, this time on what the hunt did not cover — the
6502 and the debugger, memory and the slot bus, the Apple's picture path,
the Disk II and storage, sessions and threads, SDK / libretro / packaging,
the main sound cards, printers / ROMs / disk tools, the user interface, and
CLAUDE.md itself — each sentence checked against the code beside it. About
three hundred corrections applied, each re-verified before the
edit (stale `file:line`s and MAME pins, renamed functions and menus, figures,
lock and thread claims, "verbatim port" claims, public SDK header comments).

- **A `.dsk`/`.po` deleted while mounted is written again whole** (owner's
  ruling, "comme les woz et les 3,5"), decoded from its captured surface;
  the tests that used a removed file as their save failure now put a
  directory in its place (`media_external_change`, `disk_writeback_smoke`).
- **The Workstation Card's 65C02 runs at Q3, twice Φ0**: [A] the board's
  netlist (markadev's KiCad source @ c36f316b), [B] the IIe TechRef's Q3,
  [C] the firmware's LocalTalk transmit loop, which needs ~1.76 MHz. At a
  plain 2× its POST misses its budget on NTSC, so each SCC access costs one
  stretch cycle ([F]: the firmware bounds it to 1-4); its interval timer is
  1024 Φ0 ([C] the IRQ handler's cascade, 8 ppm). The card now joins the
  network in 2.95 s instead of 5.5 s (`workstation_card_smoke`,
  `workstation_card_pacing`).
- **Four storage bugs.** A mount, an eject or a retype through the storage
  coordinator (Disk Library, drive rack, Internal Disks & Media, Eject All)
  did not end an input recording, so its playback failed at the next
  checkpoint; the Disk Library's "Mounted" header lock notched the shown
  file instead of a diverted mount's copy, and read the process default
  instead of the file's bit; a SmartPort type change saved the outgoing
  unit under `stateMutex` (`storage_lock_budget`).
- **Two labels.** The CRT Settings header named a mode the Display menu
  does not ("TV 50% line blur"); two panels still sent the user to a "Slot
  Manager" that no longer exists (now Slot Configuration).

## 2026-12-17 — Bug hunt after v1.3.3: ten slices, code and docs

Ten read-only reviewers, one slice each, then the fixes checked against the
code; doc ↔ code coherence counted as much as the bugs (about a hundred
sentences corrected). Report: `docs/archive/bug-hunt-2026-12-17.md`.

- **Media.** The TNFS cache prune could delete an image a drive held (an
  unwritten one still counts as "as downloaded"): a mounted file is never
  pruned now (`tnfs_client`). A `.dsk`/`.po` deleted while mounted is
  written again whole, decoded from its captured surface, as a WOZ, a `.nib`
  and a 3.5" were (owner's ruling): it used to pre-fill from the missing file
  and fail every retry until the rescue copy at quit; a hard disk still
  waits for its file (`media_external_change`, `disk_writeback_smoke`). A
  Liron bay whose 3.5"
  mount was refused tells its drive the disk left again.
- **CLI and input.** `--slot` flags are applied in rounds, so their order no
  longer decides the machine (`--slot 4=grappler --slot 1=empty` left no
  Grappler at all). `--preset` / `--ii-plus` after `--session-load` are
  refused like the other start-up flags (`cli_kiosk`). A paste that fitted is
  no longer reported cut because of a dropped LF (`paste_smoke`). On a //c,
  the RGB adapter is slot 7's only, never the slot-3 header.
- **Accelerators, memory, clocks.** A Zip Chip enabled inside a slow-down
  window opened while it was disabled got its 4 MHz back where the host's
  tick fell — the pacing law broken (`zip_chip`). A restored ThunderClock
  offset is bounded like the No-Slot Clock's (`clock_card_smoke`). Accesses
  to an absent RamWorks bank no longer count as the last bank's in the
  debugger and the heatmap (`ramworks_smoke`).
- **AI server.** The MCP `slot_log` tool could not name its slot and always
  failed (`ai_control_server_smoke`).
- **Fonts and tunes.** A crafted TrueType composite froze the UI for
  seconds a glyph, and so did a box filling the 4-em clamp at large sizes:
  the part budget now counts every component, a box above 16 em² stays
  blank ([F], surveyed on ~250 system fonts, largest 11.4 em²), and the fill
  is up to 6× faster with bit-identical output (`paint_font`). YM2! frames
  without an R13 write keep R11/R12 ([B] ST-Sound, `ay_keys`).
- **Sound.** The MEGA Audio's four DACs share one replay cursor; each had
  its own and left and right could drift a frame apart (`sam_megaaudio`). A
  VGM/YM capture still running at quit tries numbered names and the temp
  folder, through one helper shared with the MIDI path
  (`atomic_file_replace`).
- **Graphics cards.** A VidHD with Super Hi-Res off no longer shows aux RAM
  as SHR under "Card video" or in the Card Monitor (`vidhd_card`). The Chat
  Mauve and VidHD panels' changes to machine state end an input recording
  (`frontend_device_panel_concurrency`). The E-Z Color's VDP access window
  is judged at the bus access's cycle, not the instruction's first ([F]: no
  capture of a real card; `ezcolor_card` § 8; POM1's `TMS9918` copy should
  follow).
- **Serial and ADTPro.** Stopping the Ethernet ADTPro server could ACK a
  VSDrive block it then lost, racing `vs_.close()`; a Put packet with an
  odd number of pages shifted the image; both fixed (`adt_engine`). The
  6551's character time follows the programmed word length, parity and stop
  bits ([B] W65C51N p. 12) instead of a flat 10 bits (`ssc_acia_smoke`).
- **Z80.** The LD A,I / LD A,R interrupt rule survives sessions and rewind
  (misc bit 6 of the Z80 blob; an older POM2 refuses a blob with it set,
  which only happens in that one-instruction window) (`z80_core`).
- **The Workstation Card's clock** was left open here, then settled the same
  day (entry above).

**v1.3.3 marker** — 2026-12-17. Release notes: [v1.3.3](docs/releases/v1.3.3.md). Libretro core released with it: [libretro-v1.3.3](docs/releases/libretro-v1.3.3.md).

## 2026-12-17 — Bug hunt, pass 9: the interactions

An adversarial pass over everything not yet committed, looking at how the
night's features meet. Each fix failed a test first.

- **The ROM offer closed any modal opened after it, for good.** Kept open
  every frame until answered, it re-opened over a one-shot modal opened
  while it waited (a card shortcut's confirmation, a layout dialog): at the
  root ImGui replaces the open popup with the one opened after it. It now
  waits while another popup is open and comes back once that one is
  answered (`PersistentModal.h`). Pinned by `persistent_modal`.
- **A Hayes modem or the ADTPro server that failed to start counted as a
  wanted telnet listener.** Pass 7's "asked for and refused" took any
  refused start: a modem with a host it cannot dial, or an ADTPro server
  that could not reopen its volumes, wrote `ssc_listening_slotN` on, and the
  next launch opened a listener nobody asked for. Only a telnet listener is
  kept wanted now. Pinned in `session_machine`.
- **An earlier release's boot page was taken for any slot.** A libretro
  state of v1.1.0-v1.3.2 whose Disk II sat in slot 5, loaded where it sits
  in slot 6, was accepted and installed its slot-5 page at `$C600`, which
  polls slot 5's switches: POM2's page is built for its slot and an SDK
  state does not record the slot. Only this slot's earlier page is accepted
  (the list's order checked against v1.3.2's builders). Pinned by
  `pom2_core_api`.
- **Archive down, the summary said the archive's sentence twice.** The
  SSI-263A and UniDisk dumps, which only POM2's archive has, failed with the
  archive's own error, and the summary ended with it again. Each now fails
  as "only POM2's ROM archive has it". Pinned by `rom_fetch_archive_down`
  (archive down, a RetroBIOS stand-in serving the other 59).
- **Mirror X / Y broke the Paint Editor's byte rule.** A mirrored dot of a
  mix of two hues of opposite groups, or of Rows, was written with the
  source dot's colour, into a byte of the other group: violet and orange
  gave a blue dot and a white sliver, and a full-screen Rows box under
  Mirror Y the secondary on the even lines of its top half. Each mirrored
  dot now takes the cell where it lands, as the shades did. A Greys tick
  left from a black/white mix no longer makes a hue mix a second Recent
  entry. Pinned by `hgr_paint_editor`, whose redo check now covers every
  pattern.
- **A session from before the `$E000` fold lost a watch's mode.**
  `lc1:$E000` Read and `lc2:$E000` Write are one cell since the fold; the
  second was dropped, now the modes are merged (one watch per cell, its
  access a mask). Pinned by `session_container`.
- The Beam Inspector's burst line was measured on a sample about forty
  characters short of its longest text, so a panel that wide cut "colour
  back at line N"; a frame with full burst kept the previous frame's
  "no burst" flag in its record. The Rows pattern's comment graded an
  observation of a running program [B]; it is [C], the manual [B] for what
  it says.

## 2026-12-17 — Bug hunt, pass 7: the upgrade from v1.3.2

A user built in the published v1.3.2 (several profiles, slot plans with the
SSC, Mockingboard C, Phasor, Liron, SoftCard/SoftCard II, Videoterm, CRT
overrides, layouts, configuration profiles including one called "Basic",
sessions, quick saves, an autosaved disk), then started on v1.3.3 and back.
Settings come through key by key (v1.3.3 only adds its new keys, v1.3.2
keeps them), the user's "Basic" profile still opens by that name, layouts
load, and the v1.3.2 sessions restore the same registers and RAM.

- **A serial listener the host refused stays on.** With its port taken —
  a second POM2 on the same `$HOME`, of this version or another — the quit
  wrote `ssc_listening_slotN=false`, and every later launch came up without
  the telnet listener. The card now keeps "asked for and refused"
  (`SuperSerialCard::listenWanted`); the user's Stop still turns it off.
  Pinned in `session_machine`.
- **The first-launch ROM offer tells an upgrade the truth.** A v1.3.2 user
  whose tree was complete never answered it, and v1.3.3's catalogue has
  four more downloadable dumps: the offer said the machines, the card
  firmware and the character sets "are 4 ROM files". It now says how many
  POM2 knows and how many are missing (`RomOfferText.h`, `rom_fetch`).
- Release notes: a session with the hard disk card is refused by v1.3.2
  (its ROM page, which is the record's identity, changed), and the ProDOS
  host folder's sync starting off is a change a v1.3.2 user will meet.

## 2026-12-17 — The //e calibration disk, version 2: the text band and a quick test

The calibration disk (`docs/calibration_disk.md`) gets a group G, "TEXT
BAND": a band of TEXT lines above colour bars, where a PAL monitor may grey
the top of the picture depending on how many lines carried no burst. A lab
(G1) changes the band live, a film steps it 1-24, and fifteen fixed screens
make a **quick test**: one key per screen, about five minutes, no camera, a
35-character code at the end. `tools/calibration/decode_burst.py` turns the
code into the answers and compares them with what POM2's JVC and Philips
models predict for the same screens (`pom2_burst_predict`, built on
`BurstMonitor.cpp` itself), naming the constants a disagreement bears on;
`--fit` looks for constants that satisfy the answers and every fact the
tests already pin, or says that none does. Groups A-F are unchanged, pattern
for pattern. The start page, the quick test, its result and the lab speak
English or French (V on the start page).

- **Both accesses of a text line in one line routine.** A schedule that
  keeps the burst on a text line needs TEXT off before the burst and back on
  before the first visible byte — across the line boundary that is a span
  F1 refuses. A band screen's origin is min(TEXT-off hpos, exit hpos) − 9,
  so the pair "off at g, on at t" of the same line sits in that line's own
  routine (body cycles 3-32), and the first and exit lines get their own.
  The ctest checks every access on its line and hpos, frame after frame.
- **What the disk shows is computed, and says so.** Under each band screen,
  three rows give the burst states of the first, the other and the exit
  line, the burst-less lines of the frame and their parity, and the trap —
  by the disk's own rule, labelled COMPUTED; the ctest compares them with
  `ColourBurst.h` on the frame the kernel made. The quick test shows no
  such numbers, so nothing suggests an answer.
- **A colour answer is WHERE, then WHAT.** A screen can show wrong hues,
  then grey, then colour: first where (none, the top — a white block moved
  to the first line in colour again, its line shown —, all below the band,
  the whole screen), then, when something is disturbed, what (grey, wrong
  hues, both). Each choice has its own cell under the picture, which ends at
  line 155 in the quick test; no line marks there.
- **The code checks itself.** No 0, 1, O or I; six groups, each with a
  check symbol whose odd weights catch any single wrong symbol, and the
  group number swapped groups; format version 3, and a decoder refuses any
  other. It is drawn four lines a pixel on the result page, to copy by hand,
  and does not depend on the language. Nothing is written to the disk.
- **In the quick test an answer counts only once its picture is up**: a key
  typed while the picture is drawn is dropped, not taken as the next
  screen's answer unseen.
- **Main RAM was full.** The new code runs from the language card: the
  payload is loaded at `$4000` (HGR page 2, not drawn yet), entered at
  `$6000`, and copies its first 8 KB to `$D000` at start. 126 sectors, the
  start page after 6.8 s.
- **The disk opens on a start page** (Q quick test, L lab, ESC contents,
  V the language) with the hypothesis under test in plain words; TAB flips
  the contents to group G. Its title reads CALIBRATION 2.
- **Both disks: a screen number typed at a normal pace is no longer cut.**
  "B14" landed on B4 and, on the //c disk, "M19" on M9: the "1" was
  overwritten in the keyboard latch by the next digit while the first
  screen was drawn. After a letter, and after a digit a second one may
  follow, the disk now waits about 0.7 s for the next key before drawing.
- **The //c disk** says so when its opt-in serial test times out (it showed
  the figures of the cut-off run unmarked), and its refusal on a //e or a
  IIgs no longer sends a IIgs to the //e disk, which refuses it too; the
  //e disk on a //c points to the //c disk instead of "not supported yet".

## 2026-12-17 — Four more ROMs to download: the archive `pom2_firm_202612`

POM2's ROM archive has a new item with 67 files: the Votrax SC-01A, SSI-263A,
UniDisk 3.5 and Apple II SCSI Card Rev C dumps are added, the 63 others are
byte-identical. POM2 had no download source for the last three, so the user had to
find and import them; **Download missing ROMs** now brings them, each checked
by SHA-256. With the SSI-263A ROM in place the **Automatic** speech voice is
the chip model. RetroBIOS is the fallback for the SC-01A and the SCSI card.
Pinned by `rom_fetch`.

## 2026-12-17 — Bug hunt, pass 6: the Paint Editor's patterns

A hunt through the two-colour patterns, Rows, the shades and the recent mixes
of the 16th, each defect reproduced by a test first (`hgr_paint_editor`,
`testHunt20261217`), and a randomised editor fuzzer (scratch, not kept:
about 470 000 strokes, shapes and fills in 134 000 random sessions over the
eight pages — undo and redo byte-identical, no write outside the page or
into a screen hole, the host's RAM equal to the canvas, and 44 000 checks
that a pattern painted twice equals it painted once).

- **A white pattern painted twice changed.** The white pen's "a lone dot
  gets its partner" read every lone white dot a 25 % or 50 % left as a dot
  to whiten, so the same mix painted again in a new stroke became white
  pairs (and a hue/white mix grew a dot outside its rectangle). A pattern's
  white cell is one dot now, as Fill writes it; the Solid white pen keeps
  its rule.
- **On a 16-colour page the swap button turned the left button into an
  eraser.** It swapped the hidden HGR pens too, and there `color` only tells
  the eraser from a pen: with the default black secondary, the left button
  then painted colour 0. It now swaps the pair the wells show; a session
  saved on such a page no longer gives the same pens back.
- **GR and DLGR brushes read the pattern once a block, as Fill does.** Read
  per canvas pixel, a block took the bit of the last of its 28 pixels a
  shape visited: "H lines" brushed solid black, Rows solid secondary, and a
  click took the bit of whichever pixel was under the pointer.
- A four-ink shade saved while a 16-colour page was open came back as plain
  Rows, and a Recent entry with a shade on another pattern (an edited
  settings line) drew as that pattern but gave Rows when clicked.
- The Shift box said it moves the pattern one cell right; it moves it one
  cell left (a shade's texture: two dots right). Comments and DEV.md said
  the same.

## 2026-12-17 — Bug hunt, pass 5: using it

The last pass before v1.3.3 used the program the way its users do: a
beginner, a programmer racing the beam, the calibration disks, the release
texts.

- **A symbol file written for POM2's older rule loads where it meant.**
  Bare equates became decimal on the 16th, so `BUF EQU 0300`, hex under the
  old rule, loaded silently as `$012C`. A bare all-digit number of three or
  more digits that starts with a zero is hexadecimal again (assemblers do
  not pad a decimal); `0` and `128` stay decimal. The load summary counts
  these lines ("N zero-padded equates read as hexadecimal"). Pinned in
  `debugger` (`testSymbolFilesAsAssemblersWriteThem`).
- **`--stop` now shows where it stopped.** It opened the Debugger, which
  stayed behind the Disk Library tab of its dock; it now comes to the front
  on the PC, as at a breakpoint. Pinned in `cli_runner`.
- **The first-launch ROM download offer never appeared.** A package with
  no firmware logged "first-launch offer: 58 catalogued dumps are not
  installed" and showed nothing: the modal, opened once on the first frame,
  was closed by a window POM2 focuses during start-up (ImGui closes the
  popups above a window it focuses), and since only its buttons record the
  answer, the same happened at every launch. It is now re-opened until
  answered (`PersistentModal.h`). Pinned by `persistent_modal`.
- The Welcome window and ROM Status listed the working directory among the
  ROM folders as an empty line; it is now named.
- The Welcome window sent programmers to "View ▸ Layout ▸ Debug", a menu
  item called Basic Dev since 2026-11-29, which shows the Debugger and the
  Watch window, not the Beam Inspector. `--help` called the Beam Inspector
  the Screen Inspector.
- The //c calibration disk's notes said it loads in about 10 s (14 s
  measured), that TAB stops the M19 film (it also stops by itself after the
  24th case), half a second per redraw (about a second, during which a
  second key replaces the first), and did not say that the application's
  serial card makes R2 about ten times too fast.
- Release-text corrections: the AY Inspector is under Devices ▸ Sound, the
  call list is for VS Code and MCP, a v1.3.3 session with a card v1.3.2 does
  not have is refused there, and the AppleWin and WOZ counts say what was
  done. The Hayes quit fix writes `ssc_listening_slotN` false (it does not
  leave it alone, as this file said). `m6502_nmi_timing` joined
  `tools/ctest_registered.txt`.

## 2026-12-16 — Bug hunt, pass 4: the fixes themselves

An adversarial pass over the day's fixes and features. Each defect failed a
test first.

- **After loading a libretro-v1.3.2 state, a state of this release was
  refused.** Pass 3 let a card running POM2's own boot page take an earlier
  release's page — and the card then RAN that page, so it no longer counted
  as POM2's own: going back to a save slot of this release failed with "SDK
  snapshot Disk II firmware differs". Both pages are now asked whether they
  are POM2's own, of this build or an earlier release
  (`DiskIICard::sessionIdentityAccepts`). Pinned by `pom2_core_api`.
- **A Hayes modem dialling a BBS on this computer was refused after a
  relaunch.** The quit wrote the modem's dial port as a telnet listener's
  (`ssc_listening_slotN = true`, `ssc_port_slotN` = the BBS's port): the
  next launch opened a listener on the BBS's port, and the new dial fence
  then counted that port as POM2's own. For a Hayes card the quit now
  writes `ssc_listening_slotN` false and leaves `ssc_port_slotN` alone. Pinned by `session_machine`.
- **Q1 did not silence the NO CARRIER of a remote hang-up** (or a send
  error): those two went round `HayesModem::result`. Pinned by
  `ssc_keyboard_bridge`.
- **A lone `+` sent after a pause stayed in the modem** until the guest's
  next byte (a BBS's "+ for the next page"), and a `+` after a guard
  behind one or two held ones did not start a sequence of its own. One or
  two escape characters followed by a guard with no third now go to the
  line then. Older than the day; pinned by `ssc_keyboard_bridge`.
- **A session holding `lc1:$E000` and `lc2:$E000`** (possible before the
  `$E000` fold) restored one breakpoint whose condition depended on the
  record's order. The first entry is kept whole, the second dropped.
  Pinned by `session_container`.
- Comments and docs: the listing's Known starts apply to lines when they
  are walked, not to the lines kept; the dial fence is IPv4; the 6522 model
  has three reading side effects, a real one more ([B] R6522 data sheet).

## 2026-12-16 — Disassembly listing: scrolling up no longer lands inside an instruction

Report: scrolling the Debugger's listing with the wheel sometimes shifted it
by one byte, decoding from the middle of an instruction. Two causes, both in
the step back (`DisasmNavigation.h`), which cannot be exact on 6502 code:

- **The vote picked an operand byte.** The predecessor was the one most
  chains starting in the 16 bytes before agreed on; a self-consistent
  misreading of a few instructions outvoted the real one at 25-28 of
  ~4 500 true instruction starts of each of the //e enhanced, //e and ][+
  ROMs (`$C207` in the //e enhanced ROM stepped back to `$C206`, the operand
  of `LDA $28`). The step back now takes the longest consistent run (the
  farthest start in 32 bytes whose instructions are all ones real code uses
  and that lands exactly): 3 / 2 / 1 of those starts.
- **The line above could swallow the anchor.** When no chain landed, the
  byte before was taken and decoded whole; once the wheel brought it to the
  anchor, the lines under it were decoded from there and every one of them
  was read from the middle of an instruction. Such a byte is now a `.BYTE`
  line, and the listing keeps the lines it has drawn (`DisasmWalk`): the
  wheel and Page Up / Down move along them, so scrolling back returns to
  the same lines (3-4 % of moves did not before).

What is known wins over the guess: the PC, the instructions in the
Debugger's history and profile and the PC breakpoints are starts no line
may cover (the line before them is cut to `.BYTE`); labels count, more
softly. Self-modifying code and bank switches are seen at each frame: the
lines are walked again from the first one that no longer fits, the anchor
kept. Pinned by `disasm_navigation`, now over the ROMs too (a recursive
descent as the truth: no move fails to come back, at most 0.1 % of the
lines drawn start inside an instruction, none when every start is known).

## 2026-12-16 — Bug hunt, pass 3: what ships (SDK, libretro, headless, CI)

- **libretro-v1.3.2 save states of a //c, a //c+, or any machine without
  `disk2.rom` were refused by 1.3.3.** A Disk II with no boot PROM dump runs
  POM2's own page (`DiskIIBootRom.h`), the SDK state carries that page in the
  card's identity record, and `Core::loadState` compared it byte for byte;
  1.3.3 rewrote the page (the recalibration and the ProDOS grid), so every
  such state failed as "SDK snapshot Disk II firmware differs" (checked with
  the published macOS libretro-v1.3.2 core: //c, //c+ and `pom2_disk2_firmware
  = pom2` refused, the //e with Apple's PROM, a Phasor or a speech
  Mockingboard loaded). `DiskIICard::sessionIdentityAccepts` takes POM2's own
  page of an earlier release (FNV-1a hashes of the v1.1.0-v1.3.2 pages,
  16- and 13-sector, slots 1-7) when the card runs POM2's own today, and the
  state's page comes back with it, as a desktop session's always did; Apple's
  dumps still have to match. Pinned by `pom2_core_api`
  (`testOwnBootPromFromAnOlderState`, which also pins today's page hash:
  changing the page means adding its predecessor to the list). The libretro
  core now logs why `Core::loadState` refused a state.
- **`pom2_headless` drew every capture with POM2's built-in font.** It never
  loaded a character ROM, so a //e banner came out in capitals and MouseText
  as inverse letters. It now loads the machine's set as a profile switch does
  (`loadProfileCharRom`: the //e's, the unenhanced //e's, the ][+'s) and says
  which on stderr; with none found, the built-in font as before. Pinned by
  `headless_iie_char_rom` and `headless_ii_char_rom`. A frame hash taken of
  a text screen with `--screenshot` changes where the ROM is present: the
  media-gated `wizardry_track_layout` control frame and
  `disk_capture_review`'s Choplifter frame were not re-checked (their media
  are not on this machine).
- **The Linux CI build stopped at `calibration_disk_iic_test.cpp`**: GCC 15's
  `-Wformat-truncation` (under `-Werror`) sized `M19_case%02zu` at 20 digits
  for a 16-byte buffer; the buffer is 32 bytes.

## 2026-12-16 — Beam Inspector: each line's colour burst and the monitor's answer

On composite, colour depends on each scanline's colour burst, which the TEXT
switch gates state by state (`ColourBurst.h`), and on what the monitor does
with it (`BurstMonitor.h`). The Beam Inspector now shows both, read from the
renderer's own record of the picture (`Apple2Display::burstReport`) rather
than recomputed, so the readout and the picture cannot disagree: the line's
burst states, on a PAL //e its phase step and whether the decoder is in step,
the selected monitor's answer and the line where colour returns; a one-line
summary of the frame (vertical-blanking lines included, burst-less runs with
their parity on PAL); and an optional strip beside the mode gutter
(`screen_inspector_burst_strip`, off by default) drawn by shape as well as
colour. Monochrome modes, an RGB card's picture and a card's own picture are
reported as not applicable. The tooltips grade the monitor's answer as a
model ([A]/[F]: fitted to one PAL //e and one JVC TM-1010PN; [D] for the
other two). Pinned by `colour_burst_pipelines`.

## 2026-12-16 — Bug hunt, pass 2: Disk contents, imports, the hover thumbnail, one image saved twice

A pass over the untrusted-file readers (catalogs, previews, archives, the
Disk Inspector's format map) with a coverage-guided mutation fuzzer under
ASan and UBSan, outside the tree, then over import and extraction. The
parsers held; the defects were in what writes.

- **An import into a 140 KB DOS 3.3 `.img`, `.image` or `.hdv` could write
  over another file.** The catalog lists such a disk in DOS order
  (`dos33fs::orderForPath`: only `.po` is block order), the import took the
  ProDOS layout's word for it (block order), and `Dos33Disk::open` keeps that
  hint whenever the catalog chain does not settle the order (a chain that does
  not step down one sector at a time). The import then allocated by DOS
  sector numbers and wrote them through the other skew: an existing file's
  data was overwritten and the new file was unreadable. `writeDos` asks the
  same rule as the catalog (`DiskFileImport.cpp`). Pinned by
  `disk_file_import` (LAST damaged and BIG unreadable before, both intact
  after).
- **A file imported into a ProDOS disk read "<NO DATE>".** `pom2_prodos put`
  dates what it creates since 2026-11-07; the Disk contents import, added on
  2026-12-15, did not. It stamps the file with the host's local time now.
  Pinned by `disk_file_import`.
- **Extract to… refused the file the save dialog had just agreed to
  replace.** The extraction never replaced a file (a rule from when the path
  was typed by hand), while the native choosers (macOS, Windows'
  `OFN_OVERWRITEPROMPT`, zenity `--confirm-overwrite`) ask "Replace?" first:
  a yes ended in "File exists". A path chosen in the dialog now replaces,
  except the disk being browsed or a disk a drive or another POM2 holds; a
  typed path still never replaces. UI code, not pinned by a test.
- **Quitting after a hover could wait up to 7 s a download.** The Disk
  Library's thumbnail job (`LibretroPreview.h`, "Download Libretro
  thumbnails" ticked) runs on `std::async`, whose future waits in the
  window's destructor; on a slow network curl ran to its own `--max-time`
  (6 s, then the picture's own download). The window sets a cancel flag the
  download polls, and curl is stopped. Pinned by `libretro_preview` (a
  loopback proxy that never answers: 6047 ms before, 36 ms after).
- **A picture wider or taller than the GPU's textures previewed as a blank.**
  The previews cap a picture at 8 megapixels, not a side: 66 bytes of BMP
  header open as 2 097 155 x 2, 664 bytes of JPEG as 32 515 x 255, and
  `glTexImage2D` refused them (GL_INVALID_VALUE) with nothing said. Disk
  contents now says the picture is larger than `GL_MAX_TEXTURE_SIZE` instead
  (`DiskContents_ImGui.cpp`). Found by the fuzzer; UI code, not pinned by a
  test.
- **Two saves of one image in one POM2 stood still for 10 s, then one wrote
  without its lock.** The cross-process save lock (`MediaCommitLock`, added
  on 2026-12-14) was taken by a hard disk's commit before the commit-order
  mutex, and by a floppy's after it. With the same image in a floppy drive
  (Disk II, a //c+ internal 3.5") and a hard-disk bay (HDV, SmartPort,
  Liron), two commits landing together each waited for what the other held
  until the floppy gave up after `kWait`, logged that "another POM2" was
  saving, and wrote without the lock. `commitMediaInOrder` takes the file
  lock first now, as the hard disk does (`MediaAutosave.h`). Pinned by
  `media_file_lock` (`testCommitLockOrder`: the hard disk's check waited
  9.8 s before, 0 ms after).

## 2026-12-16 — Paint Editor: patterns mix two colours

- **A white 25 % pattern gave orange dots only, and no colour gave it in
  blue.** Black and white read a pattern per dot, and that pattern's set
  bits all fall on odd dots; a lone lit dot on an HGR screen is the colour
  of its column (odd: green or orange; even: violet or blue), never white.
  Picking orange or blue instead read the pattern per colour pair, a
  different density. Patterns now mix a **primary** colour (set bits, left
  button) and a **secondary** one (clear bits; the right button's colour,
  black by default so that existing drawings come out byte for byte as
  before), or **None** to leave the page under the clear bits. **Shift**
  moves the pattern one cell: the white 25 % on even dots is its blue (or
  violet) twin. The strip shows every pattern in the two colours, live, and
  a button swaps them. The model is inspired by Blazing Paddles' two-colour
  mix (its Apple II manual, archive.org), without any clash: two hues from
  different palette groups (violet/green, blue/orange) share no byte, since
  a byte has one palette bit, so such a mix is dithered by whole bytes and
  both colours stay true (`hgrMixCell`, `HgrPaintModel.h`); where two hues'
  dots would touch (a monitor shows white there) the secondary's stays
  dark. White mixed with a hue takes that hue's palette bit. The Eraser and the right button now
  paint their colour solid (the right button used to go through the
  pattern with black gaps). The pens and the pattern are kept between
  launches. Pinned by `hgr_paint_fill_pattern` and `hgr_paint_editor`, with
  the old fill and the old brush gate as oracles.
- **Rows, Shades, Recent and Greys, inspired by Blazing Paddles
  (Baudville).** Run in POM2 and observed from its screens, Blazing
  Paddles mixes two colours line by line: the first on the even lines, the
  second on the odd ones, for every pair, so violet and orange mix at full
  width with no clash. The new **Rows** pattern does that (the same bytes as
  its mix in a filled box). A row of **Shades** offers the primary with white
  and with black at 25, 50 and 75 % — its "textured hues", built from
  POM2's own patterns — and greys for white or black. **Greys** makes a
  black/white pattern out of dot pairs, so it shows grey instead of violet
  and green stripes. **Recent** gives back the last eight mixes painted
  with in one click. Existing patterns and drawings are unchanged. Pinned
  by `hgr_paint_fill_pattern` and `hgr_paint_editor`.
  With **Rows** picked, the Shades row now holds the pair's six
  **four-ink shades**, inspired by Blazing Paddles (Baudville): the first
  colour on the even lines and the second on the odd ones, each line with
  its own texture of white or black dots, so one cell holds up to four
  tints — what Blazing Paddles' textured hues do. Earlier notes said POM2
  could not reproduce them with two pens; the pen now holds the two
  colours and a shade level, and each line's texture is GENERATED from
  that line's colour by a rule read off the program running (black-box: 432
  boxes over all 72 of its colour choices, dumped and compared; no code or
  table copied — DEV.md "Four-ink shades"). The rule gives the program's
  dots everywhere but for a colour mixed with itself, where POM2 offers the
  single-colour shades. Brush, shapes, Fill, Shift, swap, None, undo, Recent
  and the session take it; old settings strings still read
  (`hgr_paint_pattern_shade`).

## 2026-12-16 — Bug hunt: the Hayes modem's time, its dial fence, MCP and DAP banks

An adversarial pass over the serial modem, the AI control server's MCP route
and the VS Code adapter. Each fix failed a test (or a probe) first.

- **The `+++` guard ran on the host's clock.** The modem worker stamped each
  byte with `steady_clock` when it drained it, so a guest that paused one
  second of its own time was never recognised under MAX, and a guest that
  sent data and `+++` in one burst could get an escape it never waited for
  across a pause or in slow motion. Bytes now carry the machine time at
  which the guest wrote them (`SuperSerialCard::lineSeconds`, the stamps
  travel with the TX ring), and the trailing guard waits for any byte still
  queued (DEV § Super Serial Card, "The Hayes modem keeps the machine's
  time"). The held `+++` stays held: the Hayes patent's claims send the
  sequence to the line only when the escape fails.
- **AT init strings with S-registers answered ERROR.** `ATS0=0`, `S12=…`,
  `Sr?`, `AT&F`, `ATQ1` and `ATO1` are accepted now; S2 and S12 act.
- **The guest could dial POM2's own listeners.** A BBS host of `127.0.0.1`
  and the AI control port made the modem a path from the guest to the
  control server. Loopback on any of POM2's listener ports is refused unless
  `uthernet_allow_loopback`, from the same list the Uthernet II's fence uses
  (`OwnListenerPorts.h`).
- **MCP `program_load` refused `bank`**, which `POST /program/load` takes:
  the tool's schema lacked it, so every call naming a bank was "Arguments do
  not match tool schema".
- **The VS Code adapter loaded a banked program into the CPU's mapping.** A
  launch with `"bank": "aux0"` set its breakpoints in aux0 and put the
  program in main, so none was ever reached; it now passes the bank to
  `/program/load`.

## 2026-12-16 — Bug hunt: ALTCHAR's column, the column in flight

An adversarial pass over the day's display work (the column in flight at a
mid-line change of shift rate) and the 12-15 seams. Three defects, each
failing a test before the fix (DEV § Beam-racing: the per-kind table and
"The column in flight").

- **ALTCHAR landed two columns right of a real //e.** It was placed with
  TEXT (`hpos − 23`), unmeasured. arekkusu42's VIDSYNC — one loop for every
  switch, compensating each switch's latency in its own timing — photographed
  on a real //e (MAME PR #15247) shows its ALTCHAR box of Apple logos exactly
  between the chevrons; on the same disk POM2 drew the logos two columns
  right. ALTCHAR is now one column left of PAGE2 (`hpos − 25`), with AN3
  under 80COL off; the debugger's beam view follows.
- **TEXT's eighth dot in flight came from the wrong place.** A TEXT pattern
  squeezed by a TEXT → LORES switch shows its eighth dot, the //e video
  ROM's MSB (the cell's background). It was taken from the glyph's bottom
  row, which is lit on '_' and ten MouseText glyphs; it is read from the
  ROM now.
- **Two changes of rate one column apart** (`JMP ($C056)` touches $C056
  then $C057 on consecutive cycles): the LUT re-decode of the second one
  re-read the first column in flight in the middle segment's mode, two
  wrong pixels. The OE and AppleWin signal was right.

Also documented, not changed: the PAL decoder's prediction for runs of
burst-less lines (1 and even runs keep their colour, odd runs from 3 lose it:
the parity of the two switches, not the two-line hold), pinned in
`colour_burst`; and a switch whose new mode would start at column 40 (an
access at hpos 64, TEXT at 63), which leaves column 39 unmodelled.

## 2026-12-16 — Bug hunt: debugger banks, ld65 label files, the SCSI card's $C800

An adversarial pass over the day's debugger work and the 12-15 one
(expressions, range watches, MCP/DAP). Three defects, each failing a test
before the fix (DEV § Debugger, "Bug hunt of the same day").

- **`lc1:$E000` / `lc2:$E000` never stopped.** The language card's
  `$E000-$FFFF` is one shared 8 KB that every access reports as `lc0`, but a
  breakpoint, a watch, a label or a source-map row spelt with a `$D000` bank
  there was kept as typed and matched nothing — a range watch
  `lc2:D000..FFFF` was blind above `$DFFF` — while `--load lc2:E000:` wrote
  the shared cell. `physicalCell` now names that cell (segment 0), the source
  map cuts its rows at `$E000`, and the VS Code adapter keys the same way.
- **A cc65 label file (`ld65 -Ln`) with two `.proc`s using the same local
  label was refused whole** ("Invalid or conflicting symbol"): ld65 writes a
  scoped label by its own name, so `.loop` appears with two addresses. A
  label-list row repeating a name elsewhere is now skipped and counted, the
  first address kept; assignments still refuse a second address.
- **The Apple II SCSI card's `$C800` RAM and ROM showed as BRKs** in the
  listing, and Break on BRK stopped on every instruction its firmware ran
  there: the card had no side-effect-free peek of the window. It has one.

## 2026-12-16 — Bug hunt: the 6522 page, the SC-01A's clock, the Welcome button

Three defects in the day's work and the Sound/Speech I, each reproduced by a
test (or, for the last, read in the code) before the fix.

- **The debugger's ROM patch took the Mockingboard's 6522 page as firmware.**
  Once the card answered `peekSlotRom` (above), Assemble with "Allow ROM
  writes" at `$C404` was accepted — and `Memory::patchedRomByte` then handed
  the CPU's own read of T1CL the patched byte whenever the counter held the
  value it had when patched, once a lap. The panel says "I/O is protected".
  A card whose page is a chip's registers now says so
  (`SlotPeripheral::slotPageIsRegisters`: the Mockingboard, the Phasor, the
  Echo+), and `patchDebugRom` refuses it (`mockingboard_debug_peek`).
- **The Sound/Speech I's SC-01A ignored the speed menu and the PAL clock.**
  Its samples are made on the bus clock, one per 18 ticks, but the mix
  consumed a fixed 1 022 727 / 18 a host second: at x2 the voice kept its
  x1 pitch (the ring overflowed), and on a PAL machine — the default — the
  consumer outran the producer and the ring ran dry every buffer, a 50 Hz
  crackle of 7-sample gaps. It now drains at the replay's bus ticks per
  sample, k included, like the AYs (`host_pacing_law`: x2 correlates 0.996
  with the x1 voice compressed by two; no gap at PAL).
- **The Welcome panel's "Simple setup for beginners" ignored a
  settings-read-only session** (a `--kiosk` launch toggled to the GUI),
  where Machine ▸ Open configuration profile and its palette command are
  disabled; it is hidden there too.

## 2026-12-16 — The //c calibration disk

A bootable disk for a real Apple //c on the //e disk's engine
(`tools/calibration/*_iic*`, `docs/calibration_disk_iic.md`,
`build/calibration/calib_iic.dsk`): 78 numbered screens in six sections —
Le Chat Mauve's //c adapter first (power-on latch, the four two-edge
sequences, lo-res, palette, MIXED, text, HGR edges, mixed-mode boundaries,
a mid-frame latch change, 40/80 alignment, a reel of 24 sequences),
composite (the //e disk's burst, partial-burst and seam screens repeated
unchanged, so a //c photo pairs with a //e one), NTSC monitors, //c
mid-line switches, the free bench, and a results page. Why it is built the
way it is:

- **The first screen is the adapter's latch as power-on left it**, before
  the disk touches AN3 or 80COL; a mark in auxiliary memory tells a warm
  boot from a cold one. Every text page puts the adapter back in colour
  (two AN3 edges with 80COL on) and leaves DHIRES off, so a Ctrl-Reset does
  not clock it again.
- **The //c lock is on VBLINT**, a latch: each pass clears it mid-frame and
  reads it one cycle earlier than the last; every PRE then disarms the VBL
  interrupt, so it is armed only during a lock, interrupts off. The results
  page checks the lock to the column with six floating-bus reads.
- **The reel's cases are one-shot sequences** run once after the lock, at
  positions the 6502 computes for the frame it measured; the steady
  picture never clocks the latch. SPACE steps them, TAB films them.
- **Results with a check digit per line**, reads only (identity, CPU, the
  VBLINT latch rules, low 7 bits, serial status and mirrors, game port,
  power-on RAM and language card, CRC-32 of both ROM banks — the only two
  `$C028` accesses, from RAM, interrupts off). The serial clock run and the
  one-hour frame counter are opt-in, each behind a key and a warning; the
  serial run puts the port's registers back.
- **41.5 KB do not fit `$6000-$BFFF`**: the payload loads from `$0C00`,
  and the disk moves its data into the language card and its pictures into
  auxiliary memory before it draws over that area.
- **The //e payload is unchanged**: every //c difference in the shared
  engine files sits behind `.ifdef IIC`, and `build.sh --check` compares
  both committed payloads. ctest `calibration_disk_iic` boots the //c one
  on //c PAL with and without the adapter, //c NTSC (ROM 255) and //c Plus:
  every access of every screen on its line and hpos, the adapter's latch
  per screen and per reel case, the results against the ROM dumps, and
  the hazards (no `$C0C0-$C0CF`, no write to `$C100-$CFFF`, no serial
  write outside the opt-in, the VBL interrupt disarmed, the adapter left in
  colour, a //c Plus put back at its speed by Q, no write to the disk).

## 2026-12-16 — The calibration disk

A bootable disk for a real //e on a composite monitor, PAL or NTSC
(`tools/calibration/`, `docs/calibration_disk.md`): 66 numbered screens,
each held by a beam kernel exact to the cycle, to photograph and compare
with POM2's picture — the burst lost on 1 to 32 lines, partial bursts, the
TEXT-off sweep, mode-switch seams, TEXT frames, page flips, and a free
bench for beam racers. Why it is built the way it is:

- **The frame is measured, not assumed.** The same disk serves PAL and
  NTSC: it times the frame on `$C019`, locks with a read that slides one
  cycle a frame to the edge, and proves the frame length with two more
  reads before it trusts it; an accelerator left on is refused.
- **Every line's code is compiled at run time from (hpos, switch) pairs**
  (`patterns.py` is the one table; the docs' table is generated from it),
  with only instructions whose cycle counts are the same on an NMOS 6502
  and a 65C02 — a demo's 7-cycle `LSR abs,X` is exactly what it must not
  use.
- **The payload is committed** (`calib_payload.bin`): CI has no ca65, and a
  measuring instrument whose test skips is no instrument. `build.sh --check`
  (ctest `calibration_payload_current` where ca65 exists) keeps it the
  build of its sources; ctest `calibration_disk` boots it on //e PAL NMOS,
  PAL 65C02 and NTSC and checks every access against the table, frame after
  frame, and the burst of each line against POM2's own gate.
- **No marking relies on colour**: the line numbers are drawn only where
  they come out white; lo-res and double hi-res bands carry ticks only.

## 2026-12-16 — Mockingboard registers in the debugger, the white pen, profiles

A code audit found four gaps; each was reproduced by a test first. The owner added a fifth.

- **The Watch, the Memory Viewer and a read breakpoint's value show a Mockingboard's 6522 registers** at `$Cs00-$CsFF` (T1, T2, IFR...), through every variant's decode: the A/C's two 6522s, Sound II, Sound/Speech I, the MEGA Audio's read quirks, the //c's Mockingboard 4c (still the //c's own firmware until a write wakes it). They showed an unrelated byte. A peek acknowledges nothing and clocks nothing: peeking the whole page after every instruction of a T1-IRQ program leaves the machine byte-identical (`mockingboard_debug_peek`). The Phasor and the Echo+ answer the same way. The 6522's read is now its peek plus its side effects, one line of code for both; the Mockingboard Inspector's port A shows a latched value as the guest reads it. The 6522 timing is unchanged.
- **HGR Paint: the white pen turns a lone coloured dot white** (`$2000 = $88`, one orange dot, stayed orange): it lights the dot's pair partner. Only then: on a dark dot the pen still lights exactly one dot, and a drag never thickens a dot it has just drawn when it passes over it again.
- **HGR Paint: a floating paste or sprite held at the edge of a zoomed view scrolls it**, as the drawing tools did, and stays under the pointer.
- **Saving a configuration profile under an existing name replaces it** after a confirmation. The new profile is written completely first; if a step fails, the old one is kept as it was. A running profile keeps its personal layouts.
- **A built-in configuration profile, "Basic", for beginners**: first in Machine ▸ Open configuration profile, also on a fresh install, and behind **Simple setup for beginners** in the Welcome window; `--config-profile Basic` opens it. The standard machine and its default cards, the composite display, normal speed, sound on, the Apple II screen large with the drives beside it, no developer tools. Changes persist in it; **Restore original…** brings the original back. A profile of the user's own called "Basic" is never touched, and `--config-profile Basic` still opens it.

## 2026-12-16 — Display: the column in flight at a mid-line HIRES/LORES switch

On a //e, a HIRES ↔ LORES (or TEXT ↔ LORES) switch in the middle of a line
leaves the last column of the old mode in the shift register while the
rate it is clocked at changes, so that column is shifted at the new rate
for the rest of its 14 dots: an HGR byte is squeezed and wraps round (a
grey 7 MHz fringe on a composite monitor), a LORES block is stretched. A
real PAL //e on a composite monitor shows it ([A] observed by eye on a PAL
//e with a JVC TM-1010PN, 2026-12-14); POM2 showed the column unchanged.
The shift ticks are taken from S. Champailler's logic-analyser captures of
a PAL //e rev B (Accurapple @ 15ed7739, `test_g_hires_lores`,
`test_i_gr40_txt40`), the patterns from Sather, *Understanding the Apple
IIe*, ch. 8. The rule is in one place and every composite pipeline gets it:
the signal (OE GPU, its CPU twin, AppleWin) and the LUT paths' seam
re-decode. A page flip, or HIRES ↔ TEXT, does not change the rate and is
unchanged. DEV § Beam-racing has the details and what is still [F]
(a delayed HGR byte in flight, the //c, the ][ / ][+, the 80-column modes).

Corpus frames re-recorded after a pixel comparison, every changed pixel in
the column in flight of a switch on its line (or the two decode pixels
beside it): `dix-oldskool-iic` checkerboard-a/b/c (51, 30, 12 pixels),
`deater-hectic` raster / raster-later (1041, 1040), `deater-lemm`
level-intro (7). Four titles CI does not run had gone stale and are
re-recorded too: `dix-auto` since the SmartPort driver masks interrupts
(87466431 — the load is a few cycles longer, every part is caught a frame
or two away; the 18 parts compared side by side), `dirtbike`,
`deater-midline` and `deater-heartbeat` since cb9e21f7 (the old frames are
still in the new run, one or two frames away). Pinned by `horizontal_split_composite` and
`horizontal_split`.

## 2026-12-16 — Debugger: pause, BRK, the written cell, symbol files, chosen banks

A code audit of the debugger found six gaps; each was reproduced by a test first.

- **Pausing (F3, the toolbar, Machine ▸ Pause) brings an open Debugger forward** on the PC, so Space steps instead of reaching the guest. A closed Debugger stays closed: pausing a game must not open it.
- **Break on BRK** (Breakpoints tab, remembered between launches): stops before any `BRK` executes; Run and Step go through it. Decided in the debugger's own instruction hook, so with the option off the CPU keeps its fast loop.
- **The note at the right of the PC line names the cell a store writes**, with its bank when that is not the one read: `aux0:0300:22` under RAMWRT, `lc2:D000:4C` after `$C081`, `D000:4C no write` on a write-protected card. It showed the byte the CPU reads.
- **Symbol files**: a bare number in `ptr = 128` is decimal, as the assembler meant it (it was read as `$0128`); AppleWin and VICE lists keep their bare hex. A line POM2 cannot read (ACME's `!addr` and `+2` forms are now read; an expression, a Merlin `]LOOP`) is skipped and counted instead of refusing the whole file. An `!addr` label wins over a constant at the same address, and the other names show in a tooltip.
- **Writing into a chosen bank**: the Assemble tab's **Target** (LC bank 1 / 2, main, aux), `--load lc2:D000:part.bin` and `POST /program/load`'s `"bank"` put the bytes in that bank's RAM whatever is mapped, write-protected card included. A plain `--load D000:` is unchanged.
- A stale comment said a session had no switched-off breakpoints to save; it has had them since the 14th.

## 2026-12-14 — Videoterm character ROMs and Mockingboard regression

Slot Configuration now lets each Videoterm socket use a raw 2 KiB
character ROM. Apply cold-boots with the selected pair. Blank paths use
the stock sets, and a missing custom file falls back to the stock setting
with a warning. The optional Videx Hangul boot test checks the rendered
glyph from Dongsu Jang's disk.

The [Mockingboard corpus check](tests/corpus/README.md#videoterm-and-mockingboard-checks)
boots bech-t's demo, checks both AYs against a six-voice VGM reference and
verifies that the 50 Hz IRQ demo reports zero lost ticks.

## 2026-12-14 — Bug hunt over the last days' code

Five reviewers over what was new since the 12th, and what the rounds of that day had not covered. [The report](docs/audits/bug-hunt-2026-12-14.md) has the whole list.

- **Two POM2 windows saving one disk image at the same moment** no longer lose one of the two saves. Both found the file unchanged and both replaced it; the first had said "saved". The check, the write and the stamp are now one step for every POM2 on the computer (`MediaCommitLock`), and the second disk goes to its `.guest-…` copy as intended.
- **Sessions with a hard disk card saved by v1.3.2 load again.** The card's ROM page changed on the 13th and its sessions were refused; a rebuilt machine now gets the page the session was saved on.
- **A `.nib` full of zeros can be formatted again**, which the 300 rpm change of the 13th had broken.
- **`pom2_headless` without Apple's P6 PROM** wrote damaged sectors with a WOZ mounted: its Disk II did not know the CPU's cycle.
- **A damaged layout file** no longer crashes POM2, or hangs it. `imgui.ini` goes through the same check at launch.
- **A breakpoint asked for where one is switched off** is switched on; `--break` after a `--session-load` never stopped. Loading a session no longer drops your symbol files when it names none.
- **Loading a session no longer replays an envelope note that had ended** (Mockingboard, Phasor, Echo+), and the Echo+ places a register write inside the host sample, as the two others do.
- **Paint**: patterns are as dense in green and orange as in violet and blue; a still click near the edge no longer draws a line.
- **Cassette deck**: MUTE is kept as a mute, not as volume 0.
- **Rewind**: a frame taken right after a CLI, SEI or PLP no longer costs two whole copies of the memory.
- **v1.3.2 no longer refuses a session saved now** because a breakpoint is switched off or a second symbol file is loaded. What it does not know is in a section it skips. A session also carries an interrupt the Workstation Card's CPU has just masked or accepted.
- **The AY's envelope follows the chips, not MAME**, on the default voicing too (the owner's ruling). Any write to R13 starts its period over, so a buzz bass steps a fixed time after each note, and a period of 0 counts as 1; MAME keeps the old count running and steps twice as fast at 0. Evidence: the 8910 die's netlist, its envelope half simulated, and the published 8913 measurements. This changes how every Mockingboard, Phasor and Echo+ sounds on such music. Pinned `ay8913_voicing`, `ay_mame_parity`.
- **Paint: a second Ctrl+Z goes through** where the page was changed by something with no undo (a Stamp to page, a running program). What was changed since is left as it is.
- **AY-3-8913 voicing** (2026-12-13): its counters, noise and envelope follow the published die study, no longer an inference.

## 2026-12-12 — Two defects behind AppleWin's workarounds

Reading what AppleWin patches, and for which title, then asking POM2 the same question.

- **A stick held right or down is a longer pulse than 255 counts.** POM2 ended it at 255 x 11 cycles; a 150 kΩ pot runs to 3300 µs, about 306 counts (Sather). PREAD stops at 255 and never showed it; *Learning with Leeper* counts with its own loop and could not go right or down. AppleWin uses 287, tuned on that game. 0 to 254 are unchanged. Pinned `input_io_smoke`.
- **A Disk II head stays on its quarter track when both magnets go off.** A program can only release them one after the other, and the head followed the last one, half a step away (Sather, *Understanding the Apple IIe* p. 9-13; AppleWin GH#1110, A2osX's 3/4-track disks). A step undone within 256 cycles by the release of every magnet now never happened, as it already did for an opposing magnet. Pinned `diskii_motor_coast`.

- **An Applesauce capture (`.a2r`) keeps the reading whose sectors are valid.** A capture holds several passes over each track and POM2 took the longest, a damaged one included: *Accolade's Comics* did not boot for one bad sector of track 3 that the four other passes read. A sector bad in every pass is the disk's own and changes nothing. Pinned `exchange_media`.

- **AppleWin's 342 closed bugs, sorted and asked of POM2**: [the page](docs/audits/applewin-closed-bugs-2026-12-12.md) has what was tried. The next entries come from it, down to *Troll Sports Math*.
- **Without Apple's P6 PROM, a sector image answers at every even Disk II address.** The card puts its data register on the bus for any of them (Sather, *Understanding the Apple II*, Table 9.1); POM2's simple gate did it at `$C0nC` only, so a loader that reads through `$C0n0` hung on an install with no dumps. With the PROM, and for WOZ images, it was right already. Pinned `diskii_motor_coast`. From AppleWin GH#672 and GH#673, the second still open there.
- **POM2's own Disk II boot PROM starts two more kinds of disk** (the browser build, and any install with no `roms/disk2.rom`). It leaves phase 0 energised, as Apple's does: a loader that steps without checking where it is ran four half tracks ahead (*Mabel's Mansion*). And its read routine sits where an earlier ProDOS block 0 patches it, one byte further than the one of 2.4.3 needs (an *Ultima I* boot disk printed `ERR`). Pinned `diskii_pom2_boot_prom`.
- **65C02: a one-byte instruction reads the byte after it**, as the NMOS part does. Only code run from the soft switches can tell. Peter Ferrie's "emulator killer" (AppleWin GH#728) ends as on his hardware, on a ][+, a //e and an Enhanced //e. Pinned `vapor_lock`.
- **ProDOS formats a 5.25" `.po`/`.dsk` again: the disk now turns at 300 rpm.** Apple's Filer answered `DISK II DRIVE TOO SLOW`. A sector image's track carried 6656 nibbles, a turn of 215 ms; it now holds what 200 ms holds. Everything on a sector image loads about 7 % faster, as on a real drive. A `.nib` keeps the file's 6656 until a program writes a whole turn of it: it then holds that turn, so ProDOS formats one too, blank or not. Pinned `disk_writeflux_anchor`, `disk_cnib2_smoke`.
- **A blank WOZ mounts, and can be formatted.** A disk whose map has no track at all, as AppleWin makes one, was refused. Formatted, it takes a copy from Passport, which plays. Pinned `woz_unmapped_track_write`.
- **The SmartPort 3.5 card is a SmartPort card without `roms/liron.rom` too.** POM2's own page said `$Cn07` = `$01`, "a plain block device", in every machine; only a //c needs that. OzDOS now boots to its menu on a fresh install, and ProDOS sees the same units with the dump and without. Pinned `smartport_card_smoke`.
- **DOS 3.2's `INIT` works.** It ended in `I/O ERROR` after 65 tries on track 0. The head of a nibble image was placed from the widths of the bytes on the track, and this format changes them, so it fell back three sectors as the write ended; it now stays just after what it wrote. A `.d13` formatted that way can be saved too: DOS 3.2 leaves its new sectors with no data field, and they are stored as zeros. Pinned `diskii_boot13`.
- **DOS.MASTER hard disks boot from the `hdv` card.** They call the driver at `$Cn0A`, its address on Apple's Liron and on the CFFA, and POM2 had the middle of its boot code there: `ERR`. The card also gives the disk's real size in `$CnFC`, not 60 138 blocks whatever is mounted: ALS's CP/M Plus reads it there, and the programs of its 800K volume, taken for damaged until now, run. Pinned `hdv_driver_result`.
- **Without Apple's P6 PROM, the Disk II data register shows the next nibble arriving**, one bit at a time, as the shift register does. It stood still between two bytes, and *Wizardry V*'s search for a second drive never succeeded. Pinned `diskii_motor_coast`.
- **The //c+ reads its 5.25" disks as its IWM does.** Its ROM sets the chip's asynchronous mode, where a byte waits until it is read, and relies on it: one byte of each field comes 38 cycles after the last. POM2 let it go as a Disk II does, so a block read could fail on every turn (`$27`). Pinned `pom2_core_api`.
- **`prodos_synth_failed_flush` fails its save again.** Since the same day's bug hunt a directory in the way no longer fails one, so the test skipped itself and the Linux CI refused the skip.
- **Troll Sports Math: why Casso's fingerprint differed.** The picture is the same in POM2, MAME and Casso. The game leaves 40 hidden bytes of the hi-res page unwritten, so a hash of the whole page holds each emulator's power-on RAM: with Casso's pattern POM2 gives Casso's `35B52330`. Nothing to change in the 3.5" drive. Pinned `troll_sports_math`.

## 2026-12-12 — Third bug hunt of the day

Two reviewers re-read the second round's fixes, eight took what neither round had covered. [The report](docs/audits/all-pom2-bug-hunt-2026-12-12.md#round-three-the-same-day) has the whole list.

- **Disks on an exFAT stick (macOS)**: when a save failed, the copy that keeps the guest's writes could not be made either. `AtomicFileReplace.h` now claims the name with `O_EXCL`.
- **An image reached through a link, its stick taken out**: the save replaced the link with a file and said it had worked. It is refused, and stays owed.
- **Very long file names** could be mounted and never saved.
- **Changing a hard disk while the machine writes to it** (HDV card, DAN ][) put the end of the block in the new disk's boot block. A 3.5" drive had the same fault.
- **ProDOS host folder**: the rule of the second round (never overwrite a file POM2 did not write) now holds in folders made after the mount too.
- **`--ii-plus`, and an install with only a ][+ ROM, ran a 65C02**; a saved //e Enhanced started with a ][+'s cards.
- **Leaving a loaded session's machine** for another profile no longer empties the startup disks.
- **A damaged session** can no longer freeze the machine in the IWM's catch-up.
- **ADTPro Server**: cassette transfers at the client's default settings no longer fail on POM2's side; a ProDOS disk named `.dsk` is sent in the right order; two servers no longer overwrite each other's batch; 300 baud works.
- **TransWarp**: paddles read once, and the beam keeps its time through the card's slow windows.
- **Debugger**: Step stops at an interrupt's handler even with nothing armed; VICE and ACME label files load; the Beam Inspector is right at TEXT and MIXED switches.
- **`pom2_cpm`**: a full disk no longer destroys the image, and a disk with a CP/M Plus password opens.
- **Kiosk**: RESTART boots what is being played, a hard disk included.
- **Browser**: AltGr types `@ # { [` again on Linux and Windows, the mouse capture holds, and a short first visit no longer leaves the screen undocked.
- **Character sets**: a 1983 //e without its dump (the browser) has it rebuilt from the Enhanced //e's, byte for byte: the two differ by the 32 MouseText glyphs. A machine with none draws POM2's built-in font, and ROM Status says so; it kept the glyphs of the machine before.
- **An NMI that falls in a `BRK`** (or in an IRQ's entry) takes its vector on an NMOS 6502, in the five clocks a real part does it; the card says when its line fell (`assertNmi`, `M6502::setNMI`). A 65C02 ends the sequence and the NMI's follows at once, none of the first handler run. Pinned `m6502_nmi_timing`, whose tables are a real NES's and a real WDC 65C02's.
- **65C02**: no interrupt begins right after a one-cycle NOP, nor in a string of them (measured on a Rockwell part by Jeff Laughton).
- **Z80 cards**: an interrupt taken right after `LD A,I` or `LD A,R` clears P/V, as on the chip (Zilog UM0080).

## 2026-12-12 — Second bug hunt of the day

Two of the ten reviewers re-read the morning's fixes, eight took what it had not covered. [The report](docs/audits/all-pom2-bug-hunt-2026-12-12.md#round-two-the-same-day) has the whole list.

- **ProDOS host folder: the sync is an opt-in again.** Since 2026-09-08 ejecting the volume wrote the guest's changes into the real folder whatever the tick said, against the documentation. Off by default, "Sync to host folder" in the HDV and SmartPort panels, remembered (`prodos_folder_sync`).
- **ProDOS host folder: a host file POM2 did not write is never overwritten.** Only its date protected it, and a move, `cp -p` or the Finder keep the old one. Its bytes are compared now.
- **SDK and libretro, with an accelerator** (the //c Plus always has one): the Disk II coasted in the CPU's time and the states taken meanwhile were refused, so rewind, run-ahead and netplay stopped for that long. A restored state also took a floppy's write protection off, and two players in two time zones read two dates.
- **Linux packages: FujiNet-PC can start.** It was installed without its executable bit; the copy v1.3.2 made in the user's folder is repaired.
- **PNG exports on a full disk** (print history, Save sheet, Paint) reported success over the previous good file: the encoder checks neither its write nor its close. `PngFile.h`.
- **PostScript**: an error at the end of a job no longer loses the pages before it, and a pause in mid-job no longer cuts it in two.
- **Print screen** keeps the picture's proportions in 80 columns, DHGR, Videx, UltraTerm and VidHD modes.
- **Recorded takes** (WAV, VGM, YM) survive a Cancel and a failed write. One nobody stopped is kept at quit, in the user data folder, as the MIDI ones were.
- **MIDI**: a rewind silences the port; a note-off after it could be read as a volume change.
- **The Super Serial Card's telnet listener** refuses a web page's request, which was typed on the guest's keyboard.
- **AI server**: session and snapshot saves are refused while the machine is being rebuilt, as the loads were.
- **Paint**: Fill no longer leaks round a line drawn across the whole page.
- **Keys typed while firing with the mouse** reach the machine.
- **Browser**: one Alt-Tab no longer ends the keyboard joystick; Esc gives the pointer back; the right Alt key is Solid-Apple; a disk dropped on a drive picture goes into that drive instead of restarting the machine.
- **The morning's fixes, corrected**: with Apple's P6 PROM a session saved after a disk write could not be loaded by 1.3.2; an indexed store still tripped a read breakpoint; quitting out of paper lost a line.

## 2026-12-12 — Bug hunt over all of POM2, code and docs

Ten reviewers, one slice each, under [the standing brief](docs/audits/BRIEF-bug-hunt.md), with the code written since the hunt of 2026-12-09 first. [The report](docs/audits/all-pom2-bug-hunt-2026-12-12.md) has every finding, what pins it, what was left and what is not known. What a user could meet:

- **Disk II without Apple's P6 PROM: one write phase in four corrupted the sector** — the browser build, as soon as a WOZ was in *either* drive, and any 13-sector disk. POM2's own sequencer loaded its register for as long as Q6 was high; `STA $C08D,X` reads the switch one cycle before it writes, so that was five cycles, longer than a bit cell, and each byte lost its last bit. The load now counts from the CPU's write. The test that should have seen it wrote without the false read; it makes it now.
- **The debugger's memory breakpoints and the heatmap on a 6502** (][, ][+, unenhanced //e) counted the bytes the CPU fetches and drops: a table after an `RTS` was "read by" it, a pass count ran out twice as fast. Regression of 2026-12-11. A bus watch (the SDK's) still sees every cycle; the debugger and the heatmap see the program's reads (`Memory::readDiscarded`).
- **Disk contents** refused a whole disk when two catalog entries shared a name: thirteen of 81 real disks tried (Beagle Bros, GPLE, MacroWorks), whose catalogs are decorated with title lines. Repeats are numbered and listed as unreadable. `GAME` and `Game` are two files for DOS: `rm`, `put` and extraction took the first. A program with leftover pairs after its length reads, and no longer blocks every `put`. Extracted files are offered under a name that keeps type and address (`GAME#062000`). FLUX tracks of a WOZ 2.1 are read. A crafted image can no longer freeze the window for seconds.
- **Previews**: in the browser a malformed file killed the tab, with the machine and its unsaved writes. One Applesoft program in three was refused for a byte after its end; a file's name no longer overrides its type (`BBROS.LOGO` is a picture); machine code is not a Bank Street Writer document; nested `@IF`s and oversized files are bounded.
- **Previews, after the report**: selecting a film no longer freezes the window; it is read a few milliseconds a frame. Bank Street Writer text keeps its `@` and brackets, and **View as ▸ Apple text, French letters** shows é, è, à, ù, ç for a French disk.
- **Disk Inspector, Formats**: the splices a real `INIT` leaves are a gap, not orange or red.
- **ImageWriter**: after Tear off, Load paper, FORM FEED or LINE FEED, a `CTRL-X` put the head back on the paper that had left, and the next line was printed nowhere.
- **Sessions**: one saved while an SSI263's rate had changed mid-phoneme brought the next request 55 ms early (new optional section `SSIPACE`); one saved after a SCSI disk was ejected mid-write never loaded again; a crafted one made the SCSI card read past its command. A Liron record is again the one 1.3.2 reads unless a UniDisk ran its own code.
- **Liron / UniDisk**: code downloaded into the drive that stopped its processor left the bay answering `$27` for good, power-off included; an eject it strobed wrote the image on the CPU thread behind the bay's back.
- **Apple SCSI card**: its ROM is identified when dropped on the window; `POM2 game.hdv` uses the plugged card instead of adding one; disk turbo works with it; the status byte no longer shows the last data byte. DAN ][ and Liron hard-disk lamps go out.
- **Apple SCSI card, RESET in the middle of a write**: the bus is freed and the block keeps its contents; the driver used to finish it with filler. Whether the real card does is not known ([F]). *Reversed on 2026-12-22: the slot's RESET resets the 5380 alone, as before; the bus reset moved to a power cycle (see that day's entry).*
- **Quit** prints what a deselected or paperless ImageWriter still holds, instead of dropping it.
- **Built-in network** with a port forward and a Uthernet II: unread discovery probes filled the queue in four minutes and the first DHCP offer was dropped.
- **Speaker SFX editor**: silent while the machine was stopped, and up to four semitones flat on the high cues.
- **Browser**: a failed read of the stored settings at startup is no longer followed by a push that erases them.
- **Build**: GCC and MSVC compile the disk previews again (`pascal` is a Windows macro, two shadowed names). The release workflow fetches the guest scenarios' disks, without which its skip guard would have failed the next tag.

## 2026-12-12 — Disk Inspector: what DOS would read of a 5.25" disk

- The Disk Inspector's 5.25" surface has a **Formats** picture, on by default (tick beside *Color*): the flux of what a stock DOS 3.3 RWTS would read — address and data fields, sync, gaps — stays in the density colours, anything else turns orange (non-standard: a field without DE AA where RWTS looks, a wrong track number, a data field too far from its address field, other formats) or red (a field with DOS's layout whose bytes or checksum are wrong, or three zero cells in a row). Hovering a slice says which and why. The rules are read off the DOS 3.3 System Master's RWTS (RDADR16 $B944, READ16 $B8DC, the 6-and-2 table at $BA29) and, for 13 sectors, the DOS 3.2 System Master's, which runs the same code. Where READ's 31 reads start was measured by running each master's RWTS through its boot: 96 CPU cycles after the address field's AA on DOS 3.3, 91 on DOS 3.2, every read alike; with the data register's hold windows that puts the first read on the third byte after the AA, so a data field may sit behind at most 31 sync bytes. RDADR's polling loop reads the AA 0 to 6 cycles after it finishes, a phase that changes each revolution; RWTS retries, so a field counts as read when either end of that range finds it. `DiskFormatMap.*`, pinned by `disk_format_map` (the 31/32 edge included).
- `DiskImage::catalogSectors` moved to its own `DiskImage_Catalog.cpp`: added on 2026-12-11, it had taken `DiskImage.cpp` to 3251 lines against its 3188 ceiling (R0); the file is back to 3184.
- Why "damaged" needs the epilogue: the fastloader demo writes its own short fields behind D5 AA 96 / D5 AA AD marks. Read with DOS's lengths they failed their checksums and painted the whole disk red; a field without DE AA in DOS's place is now non-standard and ends at the next D5 AA, so the custom format reads as one orange format and its own marks are still found.

## 2026-12-11 — Disk contents, listings and the browser

- **Disk contents** shows ProDOS, SOS, DOS 3.2/3.3, 800K dual-DOS, CP/M, Pascal, RDOS, Gutenberg and Infocom catalogs, navigates directories and previews text, word-processor, spreadsheet, picture, font and animation formats (`a8bd7486`; [format inventory](docs/backlog/disk-contents-formats.md)).
- BASIC listings keep a literal DEL in strings, DATA and REM, and a byte limit past the end of memory no longer wraps.
- Browser: `.2img` uploads and links; a rejected download is aborted, not only ignored; equivalent spellings of a bundled disk's path find it; the pinch distance is rebased when a finger lifts; `serve.py` reports the port it got; a browser package with missing outputs fails before anything is staged.

## 2026-12-11 — Session compatibility and offline disk recovery

- Echo (SSI-263), Phasor and Mockingboard Sound II session records keep guest registers, request state and timers. Loading a record from the preceding writer restarts the host PCM cursor at the latched phoneme. Rewind retains its exact cursor. The session catalogue checks old and new records at 44.1 and 48 kHz, including both Phasor chips.
- Porte-Parole validates current and previous formant and bandwidth endpoints against the bundled MEA8000 frame decoder. The regression continues a charged filter through save/load and STOP, compares subsequent PCM, and injects invalid coefficients and delay-line values. The delay-line ceiling is a numerical guard in the emulator.
- New TNFS cache names use SHA-256 over host, port and path. When only a legacy FNV name exists, POM2 reports the local file. After checking its identity, use `POM2 --tnfs-open-legacy tnfs://host/path/image.po` to open that copy offline. It keeps its original name and eviction stamp. To use it independently of the cache, copy the reported image to your disk library. The regression opens a modified legacy image with the server absent and checks its contents after eviction is requested.

CI now fetches and verifies the 15 pinned inputs for the guest peripheral tests in a separate reference cache. The Rev C joins the slot identification and snapshot contract tests. The SDK bus watch checks individual NMOS JSR and RTS bus cycles, including repeated reads of the same address. The packaged ShrinkIt test disk now carries its master header CRC, and the SuperDrive write test stops each emulated call when the ROM returns.

## 2026-12-11 — Source-audit follow-up across CPU, cards and media

The [audit tables](docs/audits/sources-research-2026-12-10/README.md#follow-up-across-ten-subjects) record each source and distinguish confirmed existing behaviour from an emulator change. The regressions cover the following changes.

- NMOS 6502 timing exposes discarded reads to memory-mapped cards during indexed addressing, branches, interrupt entry and subroutine calls and returns. The CMOS indirect jump distinguishes the bus evidence for different CPU variants. MC6821 port-B strobing follows the configured direction and restore edge. The SCC decodes the short asynchronous transmit word lengths.
- MacBinary media preserve the secondary header on WOZ write-back. ZIP and gzip readers validate disk numbers and header fields. AppleSingle accepts the format’s entry-count range and checks duplicate IDs. ATA rejects invalid CHS addresses and reports ABRT for NOP. CFFA preserves the partition limits in the supplied EEPROM.
- Network regressions cover DNS label boundaries, DHCP, FujiNet unit 0 and TNFS responses. DAN ][ tests exercise the firmware’s reply lengths and the 82C55A mode-set behavior.
- The ImageWriter II self-test uses carriage width at the selected pitch and advances the first character on each line. Alternate text reads the selected character-generator glyphs, including independent patterns on replacement ROMs. Further checks cover the Z80, cassette, clock, VIA, video and audio export.
- The Disk II sequencer PROM loaders moved into the sequencer translation unit and the undocumented NOP handlers into the 6502 undocumented-instruction unit. Both changes keep the existing file-size limits.

The source-audit batch through `8dfc6897` passed 37 targeted local tests, including the idle Disk II reload, plus the file-size and documentation-reference guards. The CI run for that revision was cancelled by the next push; [the green one](https://github.com/habib256/pom2/actions/runs/48744468171) is on `356bcce2`.

The ZIP CHIP manual’s printed Table 3 was checked against the scan. Its 19 patterns describe 18 distinct speeds. The emulator currently selects stock or 4 MHz. Values $80–$83 have no printed row. [Audit and source](docs/audits/sources-research-2026-12-10/README.md#second-follow-up-across-ten-subjects)

## 2026-12-11 — Peripheral firmware, disk exchanges and SSI-263 measurements on main

These changes landed after v1.3.2, from `fd70770d` through `14b664a9`. The [Casso card audit](docs/audits/casso-cartes-2026-12-10.md) and [peripheral scenario report](docs/audits/casso-peripheral-scenarios.md) record media hashes, guest configurations, verification commands and evidence grades.

| Area | Delivered and observed |
|---|---|
| Disk II and WOZ | An Applesoft program executes after a cold start from flux. Wizardry I reaches its menu with the original track angles. A control with all 560 sectors intact and five tracks realigned reaches BRK. DOS can load and execute a host rebuild on the same mounted disk after an explicit idle-drive reload. Before reload it still sees the previous program. |
| Liron, UniDisk and SuperDrive | Troll Sports Math reaches its name prompt on IIe/Liron and IIc Plus. The UniDisk 65C02 executes downloaded code. The SuperDrive ROM writes and reads GCR blocks and the host checks the entire 800 KiB image. On IIe/SuperDrive, IIe/Liron and IIc Plus, ProDOS opens HELLO on both sides of an eject and the host checks the full replacement file (2,500 bytes). UniDisk still uses POM2’s SmartPort block transport. |
| ProDOS tools and ProFile | Merlin Pro 2.33 loads, lists and saves a 459-byte source that compares byte for byte. The ProFile 5 and 10 MB firmware tests boot ProDOS, recover a file after a cold boot and verify the last physical sector of each capacity. |
| Apple SCSI Rev C | The slot manager exposes two mountable bays, IDs 6 and 5. The NCR 5380 phase correction is exercised by the Apple driver writing and reading distinct blocks. Tests cover degraded boot, per-target sense, write protection, snapshot restore and the two orders of expansion-ROM handoff with an SSC. A missing release at $CFFF still has no electrical reference for this card pair. |
| SSC and Uthernet II | The SSC EPROM runs in slots 2 and 5. Tests cover binary loopback, Speediboot’s 280-block image and screen-hole preservation. Network scenarios exercise ARP, DNS reset and Telnet65. ADTPro VEDRIVE changes the ProDOS device list and saves, reloads and executes an Applesoft program over loopback UDP. |
| Print Shop and ImageWriter II | Print Shop running in POM2 emits the 2,097-byte capture. The POM2 page is a local RGB regression. Casso independently reproduces the ribbon planes from those commands. Physical colour and registration remain unmeasured. |
| Input, clock and archival media | The Sirius Joyport diagnostic exercises both jacks, ten contacts and retry. The No-Slot Clock matrix checks a known time at ProDOS $BF90 and MACHID in present/absent cases. The library records boot, equality to a reference image and filesystem checks as separate verdicts. |
| Mockingboard and SSI-263 | Five Casso diagnostics exercise tones, IRQs and speech. Two physical recordings anchor seven phrase comparisons at each of two rates. After filtering baseline drift, the largest duration difference was 50 ms for the recorded voice. On the first vowel of “Ouch!”, hardware measures 70.8 Hz, the native model 71.4 Hz and recorded playback 90.9 Hz. Automatic voice selection is available again in the mixer. ROM import accepts the verified Appletini text table, loose or zipped. A same-duration phone change at uniform rate now retains the pending D7 deadline. The old core fails the new 30–40 ms observation-window test. |

The final SSI-263 and import change passed 15 targeted tests, including the five guest diagnostics. Hardware timings, analogue measurements and package launches retain their individual gates in the [active queue](TODO.md).

### Stabilisation milestones archived from the TODO

Before v1.3.2, Paint issue #28 closed in `147144af`, configuration profiles and the F4 speed toggle shipped, and the Windows VidHD stack and atomic-replacement fixes passed the 30 portable tests on `20de8e89`. The full CI run on `e394f315` was green on December 9. Earlier completed items removed from the queue include Glutton boot, Step Back / Run Back and the live memory heatmap. The rewind-history heatmap remains open.

On December 10 the SmartPort ProDOS driver gained interrupt masking (`87466431`), and the ImageWriter smoke and escape tests gained 120-second timeouts (`cff6dc7f`). Desktop and libretro v1.3.2 were tagged at `7b8f5060`. The subsequent eight-domain source audit is recorded below. [v1.3.2 release](https://github.com/habib256/pom2/releases/tag/v1.3.2)

## 2026-12-10 — Better sources for POM2's claims: eight domains searched, 14 behaviours corrected

A search for grade A-C sources behind the claims the code grades [F], [E]
or [D] — eight domains (video, RGB cards, printers, ADTPro and cassette,
storage, sound, CPU and system cards, network) — then a pass that applied
them. About 230 citations rose (manuals, data sheets, specifications,
patents, ROM and firmware disassemblies, die and netlist traces), stale
comments that misdescribed the code or the source were fixed, and where a
better source contradicts the code with medium or low confidence both
readings are now written down, graded, with what would settle them.
Reports: `docs/audits/sources-research-2026-12-10/`.

Behaviour corrected, each re-read at its source and pinned by a test:

- **FujiNet, unit 0** answers as the Liron ROM does ([C] BMOW disassembly
  .LCC62-.LCCCB, [B] IIgs Firmware Reference p. 117): INIT $00, STATUS
  code ≠ 0 $21, CONTROL $1F/$21, any other call $11 — it said $28
  (`fujinet_card`).
- **Cassette record decoder**: the 0/1 boundary is the Monitor's own, 794 µs,
  not 750 µs — RDBIT is a 13-cycle loop (its BPL crosses a page), not 11
  ([C] the ROM, [B] Gayler pp. 93-96). Only POM2's decoder changes; the
  machine runs the real ROM (`cassette_records`).
- **Videx UltraTerm**: the ninth dot is blank, except for the 32 line-drawing
  and graphics characters ([B] UltraTerm manual App. Y § Y.5); MAME repeated
  the eighth dot under every glyph, so letters touched (`videx_ultraterm`).
- **ImageWriter II**: the `ESC ?` reply ends with a CR ([C] the ROM,
  iw2analysis @ d05862c0); a cut sheet's top of form is 1/6 inch below its
  edge ([B] Owner's Manual p. 44); a printer deselected with SELECT keeps
  its buffer and resumes, BUSY high on a parallel cable ([B] Technical
  Procedures, Basics 1.2) — it threw the backlog away (`imagewriter_serial`,
  `imagewriter_paper`). `ESC c` still moves no paper.
- **VidHD**: Show Scan-lines Light 75 % and Medium 50 % (were 50 / 25), the
  gap row computed as the firmware does; `$C021` bit 7 is the "Monochrome:
  Hi-Res and DHGR" flag, not a grey switch — grey is HDTV B&W only ([C]
  VidHD firmware 1.15) (`vidhd_card`, `vidhd_preferences`). Saved
  preferences keep their meaning: the key is stored, not an index.
- **AY-3-891x /RESET** clears all 16 registers, the port latches included
  ([B] GI 1982 Data Catalog p. 5-19, the 8910 die netlist); no title can tell
  — the 8913 has no ports, DIX never reads the AY (`ay_mame_parity`).
- **Zip Chip** `$C05B` bit 5 is the paddle delay ([B] ZIP CHIP manual p. 22),
  not "LC cache off" as in MAME (`zip_chip`).
- **Z8530 SCC**: no start bit in the synchronous modes ([B] Zilog SCC
  Technical Manual § 2.3.2) (`scc8530_smoke`).
- **WOZ**: an INFO version above 3 loads, reading the fields it knows ([B]
  WOZ 2.1: "use >= when checking the INFO Version"); MAME refuses it
  (`woz_load_smoke`).
- **Sony 3.5" /READY** needs a disk AND the motor running ([B] 800K drive
  ERS 699-0452-A § 3.2.4.12). This reverses part of bug hunt #9 of
  2026-09-08: the //c+ ROM's only /READY wait (`$E4C7`) runs after `$E9C5`
  turns the motor on, so the reading that it waits with the motor off is not
  in the ROM; `iicplus_boot35` boots both its disks (`smartport_35_smoke`).
- **ADTPro over the cassette line**: a packet's leader is 400 cycles (0.52 s),
  ADTPro's server sends 300. The client waits out the ROM's HEADR before it
  looks for the sync bit, 0.18-0.35 s with the 2.1.0 client and longer for a
  client whose buffer sits higher ([C] `audproto.asm:763-766` @ `v_2_1_0`,
  $FCC9-$FCD3): 300 left ~37 ms in the worst case, 400 outlasts the wait for
  any buffer address (owner's choice).

Left for the owner, both readings in the code: the AY envelope at period 0
and the R13 write (from an 8910 die read, not simulated, while every card
carries 8913s and French Touch's music depends on it); the ImageWriter's
shared quality byte, self-test ripple, CTRL-X scope and bytes received while
deselected; the VidHD reset and the `$C021` / panel field it shares; the Zip
Chip's unlocked writes (the //c+ ROM needs them at reset) and its `$C05D`
speed table (the OCR does not add up); the CCS 7710's open /DCD /CTS; the
TransWarp's `$C074 = 3` until a cold boot; the DAN ]['s queued reply; the
SmartPort error for a vanished unit; the
TNFS back-off cap (5 s against FujiNet's 3 s). The green monochrome's tint
and afterglow are a chosen look, not P31's, and the comments now say so.

**v1.3.2 marker** — 2026-12-10. Release notes: [v1.3.2](docs/releases/v1.3.2.md). Libretro core released with it: [libretro-v1.3.2](docs/releases/libretro-v1.3.2.md).

## 2026-12-10 — The SmartPort card's ProDOS driver masks interrupts

The last open item of the 2026-12-09 hunts. The SmartPort entry (`$Cn0D`
→ `$CE00`) already ran its call between PHP / SEI / CLD and PLP, as the
Liron does ([C] `roms/liron.rom` `$CBFF`, `$CBE6`); the ProDOS entry
(`$Cn0A`, `$CnFF` → `$Cn50`) did not, because the slot page has no room
for the bracket. An IRQ during the 512 bytes streamed through `$C0n3`
reached a handler with the transfer half done, and one that used `$44/$45`
or this card moved it. `$Cn50` is now `BIT $CFFF / JMP $CF20`, and the
dispatch runs at `$CF20` inside the bracket. `$CF20` is in the only run of
the real Liron bank that holds no code (`$CF1C-$CFDA`, `$FF` fill), so the
authentic bank loses nothing; a `static_assert` keeps it there. The exit
recomputes the carry from A after the PLP (`CMP #1`, the `$CE00` handler's
and the Liron's own), since the PLP gives back the caller's carry with its
I and D. Pinned by `smartport_rom_layout` § 6: stepped one instruction at
a time, I is set at every step of the stream, and the caller's I and D
come back. The bracket costs about 30 cycles a call, so the two DIX titles
that load through `JSR $C50A` (`dix-menu`, `dix-digidream-sid-iic`) were
recorded again in the corpus: their frames, compared with main's, differ
in the phase of the animation only.

## 2026-12-09 — Bug hunts over all of POM2, code and docs (6 rounds of 10 read-only reviewers)

Round 1: ten code slices, 22 findings, 21 fixed. Round 2: six code slices
(one of them a review of round 1's own fixes) and four documentation slices
— 13 findings, 12 fixed, and 123 sentences of README, the user guide,
CLAUDE.md, DEV.md, docs/ and source comments corrected against the code.
Round 3, on zones not yet covered (Z80 cards, video cards, input, network
state machines, the CI tooling, the browser and libretro, profiles and
slots, plans and THIRD-PARTY, interface headers) plus a review of round 2:
26 findings, 23 fixed, and 96 more doc corrections.
Write-up: `docs/archive/all-pom2-bug-hunt-2026-12-09.md`.

Round 4, on ten more zones (the debugger's parsers, the corpus and the
tests themselves, host services, the GL path, the media UI, the cassette,
the //c and //c+ claims, the newest docs, a robustness sweep) and a review
of round 3: 30 findings, all fixed, and 71 doc corrections. Its review
caught round 3's blank-first eviction breaking the history archiver (sheets
archived twice) and the tray's texture keys, and the case-insensitive CP/M
match merging FOO.BAS with foo.BAS. Its other fixes:

- **//c Plus 3.5" drive under the 4 MHz**: the IWM's bit-cell walker and
  the platter ran on accelerated CPU cycles, 3.9x fast once the slot-6
  slow window lapsed. The IWM now keeps the crystal's time, converted at
  `tick()`.
- **Cassette**: tape files ran 0.69 % slow on a PAL machine and PAL
  captures exported 0.69 % fast (the file timebase is NTSC nominal; now
  converted where it meets the deck's clock); the monitor's backlog is
  bounded in time (seconds behind after MAX); a long segment in deep slow
  motion was undefined behaviour; a WAV export counts idle stretches as two
  seconds, so a capture past 30 minutes exports.
- **libretro**: the per-frame capture clear also silenced the cassette
  output; the core now turns the capture off once
  (`Core::setCassetteCaptureEnabled`).
- **Sessions**: a firmware toggle under a loaded session cleared the
  session flag, and the quit then wrote the session's disks into the
  user's keys; four Eject paths dropped a session disk with no file.
- **Media UI**: New Blank wrote relative to the working directory (inside
  the macOS bundle); the Library's Floppy Emu tab listed another folder
  than the device's; its Mounted header missed Liron bays, a second block
  card and HDV units past the eighth; the Floppy Emu window re-read its
  folder every frame and SELECT could boot another image than the one
  highlighted.
- **Host services**: a URL download had no deadline of its own (~6 min on
  the UI thread); the dock layout (imgui.ini) is now committed atomically;
  `$POM2_WINDOW_SHOT` left a stale PNG on failure; the corpus's ffmpeg call
  is UTF-8 on Windows and escapes `%`.
- **Rendering**: the CRT persistence blended a minutes-old picture after
  the screen tab was hidden; the Card Monitor and a refused 3D target
  reallocated their textures every frame.
- **Tools and tests**: `pom2_headless --pal` was ignored outside capture
  mode; the cc65 / ACME converters built 263 MB maps the importer then
  refused; the Screen Inspector's page export overwrote a save made in the
  same second; two tests reported a skip over a failure; probe output
  could land in the launch directory; two developer variables overflowed.

Round 5, on ten more zones (Disk II in depth, the 6522 / AY / interrupt
path, //e paging, SmartPort and block devices, the editors, keyboard and
paste, printer cards, the core's docs, migrations) and a review of round 4:
27 findings and 90 doc corrections. Its fixes:

- **Disk II**: a 13-sector disk in drive 2 switched the card to the
  13-sector boot page, so the 16-sector disk in drive 1 never booted (the
  page now follows drive 1, the drive both PROMs boot); one endless write
  burst grew its framing indices past what a session load accepts.
- **6522 and CPU**: a restore kept the live VIA's one-cycle IRQ hold, so a
  restored IRQ came an instruction early or late depending on the machine
  running before; T2 entering pulse counting from 0 left a counter the
  snapshot bounds refuse; with the Debugger open, an /NMI latched during an
  IRQ entry was taken before the handler's first instruction (after it
  without).
- **SmartPort card**: its `$CE00` handler now does what the Liron does —
  PHP / SEI / CLD, PLP at the exit — so a call made in decimal mode no
  longer returns into its own parameter bytes and no IRQ runs mid-transfer;
  ProDOS answers `$2F` for a drive with no disk (`$28` stays for no device;
  the Liron ROM's own `$CD93`), and unit 0 with a wrong parameter count is
  `$04` before anything else, as the real EPROM answers. Every stub stays
  within the bytes it always took — the rest of that bank is the real
  Liron firmware, which the //c's SmartPort code runs — and the two //c
  corpus titles were re-recorded for the handler's extra cycles (a phase
  shift of the same pictures).
  The ATA device keeps an IDENTIFY's no-step across a restore; the block
  autosave waits for the end of a block the `hdv` card streams byte by byte.
- **Editors**: Save took the tag of the file last loaded in another mode
  (an 8 KB HGR page saved as `#060400`); the DLGR pair is now saved
  typeless (`#000400`), as one 2 KB BLOAD over both text pages and their
  screen holes is refused; two small path and locale fixes.
- **Keyboard and paste**: `--paste` cut a UTF-8 file mid-character (every
  accent typed as high-ASCII); pastes with CR LF read as "truncated";
  Open-Apple + Shift on AZERTY / QWERTZ sent the US symbol of the unshifted
  cap (the layout's shifted character is now learnt from the host's own
  typing); the on-screen Delete typed `$7F` on a ][+; the character-set
  switch read its ROM under `stateMutex`.
- **Printers**: `--printer-port` written after `--session-load` was lost when
  the load rebuilt the card (now an ordered action on the restored card);
  BUSY targets survived a slot rebuild; the SSC printer tap moved DCD/DSR
  without the line-change interrupt.
- **Migrations**: a plain //c inherited the //e's default Le Chat Mauve as
  its DB-15 adapter after any //e quit (the carry-over now needs a //c
  configuration); a later session's longer run-state record refused the
  whole session.

Round 6 (2026-12-10), on the display painters, networking, the Z80 cards,
speech and music, the AI server and the SDK, rewind and recording, the
browser build, the user documentation and the build and guards themselves,
with a review of round 5: 26 findings, 64 doc corrections. Its fixes:

- **Round 5's own**: the `$CE00` prologue stored the return address's high
  byte over its low byte (the full test run caught it too); the NMI hold now
  covers every debugged step (the Step verb and Step Back's replay, not only
  `run()`), and a restore clears it; the block autosave waits only for a
  half-streamed WRITE (one stray read held it off); the //c adapter's key is
  decided once at startup and saved, so a runtime switch cannot re-open the
  carry-over; the write framing also re-bases at the end of one long window.
- **SDK**: `readRam` / `writeRam` with a length that wrapped (`end - start`,
  end before start) copied off the caller's buffer.
- **AI server**: the token field made every keystroke the live token (and the
  empty field opened the server) — it now applies when the edit ends;
  `POST /mouse` released a button held in the GUI.
- **Browser**: a link value starting with `-` reached `main()` as a flag
  (`?s7d1=--rgb-card-invert-bit7=on` rewrote stored settings); a `?url=`
  link was replaced by the saved machine under Automatic resume; a refused
  link left the page on its splash with no word; Automatic resume claimed to
  be on when the browser's storage never answered.
- **Recording and rewind**: a `.pom2rec` over 64 MiB saved but never played
  back (one 256 MiB budget for writer and reader now); a ring emptied
  mid-scrub left F6's release with nothing to resume.
- **Races and hosts**: the FujiNet link's transport was stored unordered with
  the CPU thread's read; the CRT panel read a card's temporary mode during an
  AI `/screen`; a 64 KB SysEx went out on macOS as an empty packet.
- **Guards**: `imagewriter_serial` was missing from the ctest inventory; a
  misspelt platform tag dropped a name from it silently; `coverage.sh
  --update` could shrink the linked-sources ratchet; the probe-output guard
  could not see `fopenUtf8` / `pom2::fsPath`; the lock-scope guard missed a
  lock on the call's own line (both now have a self-test); one headless test
  accepted any failing exit; UBSan now aborts, so a halt fails a test that
  matched its line first. UI strings name the real menu paths.

Round 1's last three open items, closed the same day: the printer
history's delete, clear and preview no longer run under the printer's lock;
a restored Zip Chip / FASTChip slow-down deadline is bounded (a hand-made
state held the machine near 1 MHz until RESET); a named profile's speed is
rescaled when the start falls back to a profile of the other video standard
(x2 PAL ran as x2.38 NTSC).

Round 3's fixes:

- **libretro**: any access to $C020-$C02F on a ][ / ][+ / //e started the
  deck's capture, after which save states, rewind, run-ahead and netplay
  stopped for the rest of the session. The core drops that capture each
  frame (it never saves a tape).
- **Z80 cards**: a sea of $DD/$FD prefixes kept the SoftCard's and the ALS
  card's step loop running forever with stateMutex held (the run is now
  capped at 16 prefixes; a prefix left pending is legal state).
- **Slots**: an Abstraction Levels swap in a loaded session wrote the
  user's own slot key from the session's plan and rebuilt the user's
  layout (now through Slot Configuration's Apply); the card shortcuts
  planned from the saved plan only and plugged over a live session-only
  card without asking; `--slot N=superdrive` on a ][ / ][+ reported
  success for a card the plan then dropped; the display's card pointers
  outlived the cards for the length of a rebuild.
- **Input**: a recording's playback that ended, and a Step Back landing,
  left the recorded held keys and Open/Solid-Apple, Shift and Ctrl wires
  down (`EmulationController::releaseHostLevels`).
- **Network**: the AI server's port chosen by `--ai-control=PORT` or the
  panel was not fenced from the Uthernet II's guest (now recorded at start,
  `AiControlServer::lastListenPort`, and pushed to plugged cards).
- **Sound**: a profile switch left the printer's noise at the old speed's
  pitch and tempo.
- **Browser**: a link's drive value reached `/persistent` and `/uploads`
  spelled relatively; a flush requested during a chained flush was lost.
- **CP/M**: a lower-case directory name was listed but could not be got,
  removed or replaced.
- **Round 2's own fixes**: the VGM fold keyed on the raw sample past 2^32;
  a failed Undo deleted the session it was undoing to.
- **Package**: the bundled `DIX-fix.po` was the build without French
  Touch's DigiDream fix; it now matches the corpus's (`e375db9d…`).
- **CI**: the release gate now runs the ctest inventory (and builds the
  libretro tests it lists), the push CI checks the Tom Harte download
  count, the libretro release checks its tag against the version and warns
  on missing notes, the Pi package workflow no longer takes the printer
  samples for a ROM dump, the lock-scope guard matches the called method
  instead of any word on the line, and `wasm_setup_link` is in the ctest
  inventory.
- THIRD-PARTY now covers Casso, web-a2e, `libretro.h`, FujiNet-PC, DejaVu
  Sans Mono and the two logos.

And the four items the rounds had left open:

- **Sound cards on an accelerator change**: the speed-menu factor k was
  read from two clocks the controller sets in two calls, so the audio
  thread could render one buffer at the accelerator's factor (x4 or x1/4).
  The Mockingboard, Phasor, Echo and the A.L.F. / S.A.M. timeline now move
  k only with the call that completes the pair.
- **A slot rebuild in a loaded session** wrote the session's disks into
  the user's startup keys and dropped a session disk with no file behind
  it. It now refuses while such a disk is mounted, and puts the user's
  keys back exactly as they were.
- **The test-skip guard** missed sub-case skips worded mid-line ("…
  absent, skipped"); it reads them now, with the environmental ones
  allow-listed by name.
- **The ImageWriter's 32-sheet stack** drops blank sheets first, so a form
  feed that crosses 70 perforations keeps the printed sheet before them.
- **A modifier still held** after a playback's end or a Step Back landing
  read released until pressed again: the release is counted and the UI
  re-publishes the Apple keys, Shift and Ctrl the host holds.

Round 2 caught two regressions in round 1's fixes before they shipped: a
paper-motion debt forgiven when the moving unit was the last byte queued
(now kept across the empty queue, `ImageWriter::paperMoving`), and a
65-sheet LaserWriter job queued under one lock past the history queue's
bound (now locked and stored a sheet at a time). Its other fixes:

- **A Disk II eject committing during a profile switch or slot Apply** was
  dropped, not rescued, when its write failed: the switch's flush saw an
  empty bay and called it saved. The flush now refuses while an eject
  commits, and the AI server rescues the disk if the card went anyway.
- **Save states**: an SDK / libretro state could carry any VIA timer value
  (signed overflow on the next read, or a T1 that fired after 35 minutes);
  the card loaders now hold the session reader's bounds
  (`Via6522::snapshotCountersInRange`). `--snapshot-load` got the rebuild
  gate and the under-lock identity check POST /snapshot/load got on
  2026-12-08. The SDK's `setCpuState` now releases a CPU halted by STP, KIL
  or WAI, as its header promised.
- **Keyboard**: a store to $C010-$C01F cleared the strobe before a key
  repeat already due, which the next look then delivered.
- **Quick load**: a load that tore the machine down and then failed deleted
  the only copy of that machine (its undo checkpoint).
- **MacBinary II and III** headers are recognised (only MacBinary I was,
  and the comment cited AppleWin for the opposite of what it does).
- The refusal of a Disk II save names the drive that failed.

Round 1:

- **The printer's lock held file work.** The ImageWriter panel ran its native
  Save dialog, the PNG/PDF encoding and the durable write inside the printer's
  lock, and the history archiver its cross-process lock, index rewrite and
  encoder wait there too. The CPU thread waits on that lock at its next strobe
  with the machine's lock held: the whole machine froze while a Save dialog
  was open. The panel now copies the sheets and saves after the lock
  (`ImageWriter_ImGui::runPendingSave`); the archiver copies under it and
  stores after (`PrinterHistory::queuePage` / `addQueued`).
- **Paper motion was priced as a free parameter byte.** `ESC A 85 ESC f 1 255`
  fed 301 inches in a microsecond of machine time; three of them pushed the
  printed sheet off the page stack before the history saw it. A unit is now
  charged for the paper it really moved, and an unpaced one for every sheet it
  retired (`ImageWriter::advance`).
- **ADTPro.** The engine's open/close wrote what the window reads every frame
  outside the lock the window reads it under (a race on a Start, and on a
  server that ended by itself). A Put named after a `.guest-…` copy replaced
  the guest's diverted VSDrive writes. A real Apple II's VSDrive writes
  cleared the emulated machine's rewind history at every block
  (`Config::peerIsEmulated`). An interrupted send kept its image in memory and
  its bar on screen. The cassette line: a time jump (rewind, Step Back,
  session load) left its stamps in the old time and wedged the line for as
  long as the machine had run; it counted no host I/O, so Step Back crossed
  its exchanges and a recording did not end; it divided beam cycles by the
  ACCELERATED clock (dead under a Zip Chip); a Cancel could miss a file just
  picked up. The sound-card link's Cancel cut the engine's answer and let the
  queued file play.
- **AY Keyboard.** A VGM of N writes on one tick with a one-sample loop made
  the audio thread apply all N every sample (600x real time at 100 000); a
  header clock of 4.29 GHz on the "As written" target stepped every chip tick.
  Same-tick writes are folded at load; a clock above 40 MHz is refused
  (`kMaxAyClockHz`, a host bound).
- **Fonts.** A crafted TrueType glyph cost a quarter of a second at 96 px on
  the UI thread (active-edge scan, work bound); a BDF offset of INT_MIN was
  undefined behaviour (sscanf and `std::abs`).
- **Disks.** `pom2_dos33 put` trusted the VTOC alone and overwrote a
  catalogued file whose sectors the bitmap marked free; `pom2_prodos get` on
  Windows could write `C:X` or `A\..\X` outside the current directory
  (`hostNameWouldBePath`, shared with `pom2_dos33`, which missed `:`); the 3.5"
  flux loader charged nothing for transition lists (1 MB pinned ~560 MiB).
- **Machine.** `rescalePacingBudget` could pass `POM2_MAX_CYCLES_PER_FRAME`
  on a session rebuild; a `--cpu-max` / `--speed` / `--preset` launched under
  `--config-profile` was saved as the profile's speed; a card's per-frame
  display mode leaked to the UI thread's `getHiResMode()` while the AI server
  rendered (user mode kept apart); the Beam Inspector probed Apple RAM over an
  UltraTerm picture of 192 lines.
- Twenty-two comment and doc corrections (unpinned MAME citations in the WOZ
  loader, ADTPro `audproto.asm` lines at 3580637b, VidHD's 640x1000, a signal
  buffer size, stale lock and thread claims).

## 2026-12-09 — Bug hunt (10 finders, each checked by an adversarial verifier): ADTPro window, ImageWriter paper

41 findings confirmed of 42, about 25 distinct once merged. What a user met:

- **ImageWriter: changing the paper deselected the printer.** Cut sheets →
  Fanfold, a stack size, or Load paper measured the tear-off against the OLD
  paper's end, tripped the paper-out sensor and left Select off with no Error
  light: the Apple II then waited forever on a serial card. The tear-off's
  paper-out is now not the new paper's; the stack size is taken on Return,
  not on each key (each change tore a sheet off).
- **A blank reset used a sheet up**: Reset printer, a resolution or model
  change, the launch's restore each took a sheet off a finite stack; a saved
  one-sheet stack came up out of paper. A blank platen keeps its sheet.
- **With the perforation skip on, a line feed could run the paper back**
  (after a shorter ESC H, the head several forms down), and the first line
  after ESC v or a power-on dropped half an inch. The skip is tested on the
  head's place in its form, the top half inch skipped only when the feed
  crosses into a new form.
- **Round dots by passes**: the documented bound was wrong (a dot can land a
  1/8-pixel step from where it would alone, 3/16 for a graphics byte's lower
  pins, not 1/16), and no test compared the passes with the dots struck one
  by one — a pass shifted by a whole pixel passed every test. `setDotPasses`
  gives the reference; `testRoundDotPassesMatchTheDots` compares them (and an
  A4 line to the sheet's edge, where a pass goes dot by dot). The Dots
  setting is shown only for a head whose wire is known, with its size.
- **ADTPro, the one button**: its Cancel (and the bar's, and a step that ran
  out of time) left the cassette file queued and the keys pending, so the
  next click failed at once, or the sequence typed 2003G into a half-read
  ProDOS; a server stopped under it was not noticed. Now Cancel, an error and
  a server gone stop it and drop what it left. It also ran only while the
  window was drawn: a hidden dock tab, a collapsed window or kiosk stalled it
  (and the "disk copied" signal) — the window's follow-up now runs every
  frame, in kiosk too. It refused nothing on the //c's printer port.
- **ADTPro, dropped files**: a drop on a window in front of ADTPro, or in
  kiosk where ADTPro had been, went to ADTPro; a .nib or a .woz was "copied
  for RECEIVE" though ADTPro cannot send it; a copy that failed left half a
  file; names that differed only in case collided on Linux; several files
  dropped at once said only the last; the same volume twice filled both
  drives. The folder's list is read again every two seconds.
- **ADTPro, what the bar says**: the copied disk's name comes from the engine
  with its count (`Status::lastCopied`; the Apple II inside POM2 only ever
  said "A disk has been copied"), and goes with its server; a finished send
  no longer leaves a full progress bar; an error from another cable is not
  shown with this cable's advice; closing the window no longer reads as "the
  machine changed"; more of the server's own failure lines are in red.
- **Tests**: `adt_cassette` watches for ERR while the sequence runs (the old
  check read ADTPro's menu) and checks ProDOS's start again;
  `imagewriter_paper` pins two sheets ejected, not "at most three";
  `adt_panel_drop` covers the nibble image, the letter case and the second
  drop; the window probe's scenes no longer inherit each other's folds.
- **Docs**: USER-GUIDE describes the window as it is (the bar, three steps,
  the one button); printer_plan § 12 no longer calls the continuous form
  missing.

## 2026-12-09 — ADTPro Server: one button starts ADTPro on the Apple II inside POM2

- **For the Apple II inside POM2, "Start ADTPro" is one button**: once the
  user has the ] prompt, *Start ADTPro on the Apple II in POM2* starts the
  server if it is not running, types the keys and sends ADTPro — on the
  serial card IN#2, Ctrl-A 14B (no Return on a //c) then the start-up
  program; on the cassette sockets CALL -151, ProDOS played and started
  (2003G), the chosen client played and started. The bar follows it, with
  Cancel. A real Apple II keeps the steps, the keys to type by hand.
- The sequence is `AdtAutoStart` (src/adtpro), GUI-free, behind a driver:
  each line is typed through the raw key path, then it waits for the paste
  queue to empty plus a margin of the MACHINE's time (1 s; 8 s after 2003G),
  so the speed menu does not shorten it. `adt_speediboot` (a //e with a
  Super Serial Card, a //c's modem port) and `adt_cassette` now start ADTPro
  through it, and the transfers that follow still come out byte for byte.
- The "Type them on the Apple II in POM2" buttons of the previous entry are
  gone: the one button does it. So is "Copy these lines" under the lines to
  type, which are now shown for a real Apple II only: nothing can be pasted
  into one. A click on a disk of the folder's list copies its name only for
  the Apple II inside POM2 (to paste after RECEIVE); for a real one the
  names are plain text.

## 2026-12-09 — ADTPro Server: time left, ready steps, disks dropped in, Ctrl-A that is Ctrl-A

- **"Copy these lines" copied the WORD "Ctrl-A"**, not the key: pasted, the
  start-up command typed six letters and failed. The copy now holds the
  keystrokes — Ctrl-A as the control character $01, a Return as a line end,
  no Return after the speed on a //c. POM2's own clipboard paste drops
  control keys by design, so for the Apple II inside POM2 each block of
  lines gains **Type them on the Apple II in POM2**, which types them
  through the raw key path (`AdtMachineAccess::typeKeys`,
  `Memory::pasteRawKeys`) in one go; the paste's line-at-a-time hold keeps
  Ctrl-A back until IN#2 is taken. `adt_speediboot` now types the window's
  exact keys in one paste, on a Super Serial Card and on a //c, and ADTPro
  still starts and receives its disk.
- **Time left** on the bar while a disk moves ("about 1 min 11 s left"),
  from the rate since that transfer began.
- **Steps 1 and 2 say when they are ready**: a green check, or an amber
  mark whose tooltip says what is missing.
- **A disk image dropped on the window goes into the disk folder** (a .dsk,
  a .nib, or a volume while a server runs), never over a file already there
  ("GAMES (2).DSK"); a .po/.hdv/.2mg with nothing running still becomes a
  drive. Pinned by `adt_panel_drop`.
- **A click on a disk of the folder's list copies its name**, for ADTPro's
  RECEIVE.
- **Recent events carry the time each line arrived**, what went wrong in
  red (and in amber as the bar's last line); "Copy the events" keeps the
  times.
- **A disk copied is said**: in green in the bar for a while, and, when POM2
  is not in front, the Dock icon bounces / the taskbar button flashes
  (`requestAttention`, setting `adtpro_notify`, on by default).

## 2026-12-09 — ADTPro Server: the state always in view, one task at a time

- **A bar at the top that does not scroll away.** The state in words and
  colour, the Start / Stop button, the progress of a disk or of a file
  played to the Apple II (with Cancel), the cassette input's level, the
  error with what to do, and the last event. Before, all of it sat in step 3
  in the middle of one long column: reading the instructions of step 4 hid
  the progress and the errors, and an error's reason was in a folded list at
  the bottom.
- **The settings step aside while the server runs.** Steps 1 and 2 become a
  three-line summary (cable, disk folder, drives) with *Change the
  settings...*, which stops the server after asking — and says so when a
  disk is on its way. On Ethernet, who called and the address to type stay
  under it.
- **Step 3 shows one task at a time**, chosen by four buttons: start ADTPro
  with no disk, copy to this computer, copy to the Apple II, drives over
  the cable. It shows the first until the Apple II has asked for something,
  then copying, until a button is pressed.
- **Paths read by their end** (".../adtpro/disks", "LETTERS.PO"), the full
  one in the tooltip, typed in on a click; the disk folder lists its disk
  images with their sizes and has *Open the folder*.
- **Wide windows use their width**: steps 1-2 on the left, step 3 on the
  right, each scrolling alone.
- Less text always on screen: "not yet tried with a real Apple II" is one
  small line in the bar with its (?); how to plug the two audio cables is
  folded away; the Apple II choice sits on one line; *Send the start-up
  program* and the *Play* buttons are drawn as the step's main action.
- The window is now three files: `AdtProServer_ImGui.cpp` (setup, bar,
  layout), `AdtProServer_Apple.cpp` (step 3, events) and
  `AdtProServer_Widgets.h`; the steps are renumbered (Start is no longer a
  step, the Apple II's side is 3). Probe `adtpro_server_ui_probe` gains
  `wide`, `wide_transferring` and `task_copy`.

## 2026-12-09 — ImageWriter II: round dots faster than the square ones were

- **Printing lost no speed to the round dots.** Struck one by one, a round
  dot cost 1.8-3.2x a square cell: the anti-aliased disc touches 3 x 3 pixels
  where the cell filled 2, and most of the time went into placing each dot,
  not into its ink. Now a whole pass goes at once: the dots of a glyph, or of
  a graphics byte, are struck once at the sub-pixel phase of the pass's
  origin and that ink is laid again, eight pixels at a time, wherever the same
  pass lands at the same phase (a graphics byte is made from two halves of
  four pins, sixteen patterns, so even the first page is not spent building
  them). Measured on an Apple M-series machine, against the square cells as
  they were: a page at 144 dpi, graphics 3.45 → 2.71 ms, draft 1.10 → 0.51,
  NLQ 2.66 → 0.60; at 300 dpi 5.81 → 5.13, 1.63 → 1.01, 3.24 → 1.14. The
  square cells got faster too (2.46, 0.84, 1.95 ms at 144 dpi).
- **What moved**: each dot of a pass sits at the origin's phase, rounded to
  1/8 pixel, plus its offset, itself rounded to 1/8 pixel, instead of the sum
  being rounded once, so a dot can land one 1/8-pixel step from where it
  would fall struck alone (3/16 at most for the lower four pins of a
  graphics byte; corrected after the bug hunt, the entry first said 1/16).
  2.3 % of the bytes of a mixed test page differ, by 9/31 of ink at most; the
  eye sees no difference. Ink adds as
  min(31, a + b), so laying a pass at once is otherwise exactly laying its
  dots. A pass that reaches the edge of the sheet, or the sheet above, still
  goes dot by dot. `imagewriter_paper` pins that the cache never changes the
  page (`testRoundDotPassesAreStateless`), and the disc's own tests (area,
  solid NLQ, the single-pass seam) now run through the passes.

## 2026-12-09 — ImageWriter II: round dots, a test page for a real printer, a panel that agrees with itself

- **Round dots.** Each pin prints a round dot of the wire's diameter —
  0.30 mm on the ImageWriter II, 0.35 mm on the ImageWriter I ([B] Apple
  Technical Procedures, "Basics" 13, page image; the 0.65-of-pitch read off
  Apple's print sample is noted as biased low by scan blur) — anti-aliased at
  the page resolution, overlapping where the real ones do: NLQ and 144-dpi
  graphics are solid, draft shows its separate dots, a single 72-dpi pass
  shows the faint row seams the double pass removes. Colours still mix per
  dot. **Printer settings ▸ Dots ▸ Square** brings back the old sharp cells
  (`imagewriter_dot_shape`). It cost time, a graphics page about 3.8x
  (repaired the same day: the entry above). No number was re-blessed: the
  tests that measure where the wires strike run with square cells and say
  why; `imagewriter_paper` pins the disc itself (ink = πr², solid double
  pass, the single-pass seam). Positions, lines and sheets are unchanged.
- **A test page for a real ImageWriter II**: `tools/imagewriter_testpage.bas`
  (Applesoft, through a Super Serial Card or the //c printer port) prints,
  with rulers, each behaviour only a real printer can settle — the sheet left
  attached above, a hand-loaded sheet's first line, an over-long graphics
  line, the unassigned high-ASCII codes, backspace under a proportional
  pitch, MouseText per quality. How to run it and what to photograph:
  `docs/printer_plan.md`, the volunteer section, beside what POM2 predicts.
- **The panel says one thing.** The status bar and the status line agree in
  every state (off, deselected, the Error light, out of paper, waiting on the
  handshake, a hex dump, printing, a sheet on the platen): out of paper no
  longer reads "printing… 171 B queued". Labels no longer cut at the right,
  and "unavailable in the browser build" shows only there.
- Real software through the real Grappler+ and Super Serial Card firmware
  (DOS 3.3 CATALOG, LIST, the Grappler+'s own hi-res dump, the test page)
  printed right. A2DeskTop's PRINT.SCREEN, the one ImageWriter II program on
  this machine, could not be driven from a script; how to run it by hand,
  and the disks that would test more drivers (AppleWorks, The Print Shop,
  Publish It!, GEOS…), are in `docs/printer_plan.md` § 15.

## 2026-12-09 — ImageWriter II: the paper apart from the form

- **A program's page is no longer the sheet.** `ESC H` takes every length the
  Technical Reference allows (TR p. 61: one-inch labels print eleven to a
  sheet, a 20-inch form spans two), `ESC v` sets the top of form (TR p. 69),
  and at power-on it is where the head is (Table A-1). A sheet goes to the
  tray when the paper moves past its perforation; a reverse line feed can go
  back onto the fanfold sheet above, and a line across a perforation prints
  on both. `ESC H 0000` is ignored, and no form length can roll blank sheets
  out any more — the old clamps that stood in for this model were themselves
  the cause of the "whole stack in blanks" bug. New file
  `ImageWriter_Paper.cpp`; test `imagewriter_paper`.
- **Paper you can run out of.** Printer settings: fanfold or cut sheets, an
  endless (default, as before) or finite stack, and Load paper. Out of paper,
  the Error light comes on and the printer deselects and holds its buffer,
  the Apple II held by DTR or BUSY (TR p. 74); Select alone prints one more
  line, as the Owner's Manual says (p. 42). `ESC O` / `ESC o` switch the
  sensor off and on.
- **The front panel as on the printer**: FORM FEED works only with Select
  off (OM p. 42) — "Tear off" is POM2's own button for sending the paper to
  the tray — and holding LINE FEED gives four lines then a form feed (OM
  p. 43). `ESC >` / `ESC <` make a line cost a return pass, or not.
- **Settled from new sources**: MouseText under a proportional pitch advances
  16 dots (measured on Apple's print sample); the self-test prints the header
  Apple's Technical Procedures and the firmware's own strings describe (a
  public disassembly of an ImageWriter II ROM, RealDeuce/iw2analysis); an
  unknown `ESC` code is graded [B]. The audit matrix is at 83 of 86.
- Not in a session: the printer and its paper are host-side, so sessions are
  unchanged. Real DOS 3.3 output printed through the real Grappler+ and Super
  Serial Card firmware (text, listing, hi-res screen dump).

## 2026-12-09 — The ImageWriter II against Apple's manuals

An audit of the printer against the *ImageWriter II Technical Reference* (TR)
and the *Owner's Manual* (OM), command by command: 86 entries, 74 now correct
(50 before the audit), none that loses the stream's sync. The matrix, what
remains and the design for the continuous-form page model are in
`docs/printer_plan.md` §§ 12-14.

- **What a user will notice.**
  - **`ESC c` moves no paper** (TR p. 87, Table A-2: "Top of form:
    Unchanged"; the head returns to the left margin). POM2 used to eject the
    sheet, a deviation taken so that a short report with no form feed was not
    lost when the next program sent its init. Nothing is lost now either: the
    sheet stays on the platen, the next job prints below it, and it reaches
    the tray at the next form feed, at FORM FEED, at POWER off and at quit —
    the panel says "A printed sheet is on the platen" and when a new job is
    continuing on it. **Press FORM FEED between two jobs that must not share
    a sheet.** A mid-line `ESC c` overprints, as on the printer.
  - **Print speed follows the font**: draft 250, correspondence 180, NLQ
    45 cps (OM Table C-1 p. 84), half speed in bold (TR p. 52), 4 in/s paper.
    The "Print speed" choices are Instant / Real speed / Slow motion; a
    v1.3.1 setting of "NLQ" is migrated once to Real speed
    (`imagewriter_speed_by_font`). While printing, the panel says which line
    and about how long is left.
  - **One status line, always visible**: off, deselected (panel or the
    guest's DC3 — Select now takes it back), the Error light of DIP SW2-4
    closed with no option card (and how to get out), the Apple II waiting on
    the handshake, a hex dump, printing.
  - **Print Quality and Line Feed buttons** (deselected only, OM p. 42), the
    **DIP switches** with the factory setting (TR p. 21), read at power-on,
    the **hex dump** (SELECT held at power-on, TR pp. 16-17) and a self-test
    (FORM FEED held; its page is POM2's own — no manual prints it, [F]).
  - **MouseText** (`ESC &`, and $C0-$DF in 8-bit mode), half-height and
    scripts at their real size, the draft / NLQ face substitutions, wide and
    bold bit images.
- **The serial side.** The printer's DTR (busy under 30 bytes free, ready at
  100: TR p. 193) reaches the Super Serial Card's DSR and DCD as Apple's
  cable wires it (TR Table E-3), XON/XOFF when SW2 asks, and `ESC ?` answers
  "IW10" (+ "C" with the colour ribbon), at the card's rate in machine time.
  All of it behind the existing "Make the Apple II wait for the printer"
  option, now offered for every card that honours it; off, a program reads
  what it read before.
- **`ESC D` / `ESC Z` read their pattern bytes as 8 bits** (TR pp. 36, 86):
  `ESC D $80 NUL` could not be reached. The TR itself warns (p. 32) that
  Applesoft, which sets bit 7 on everything, then flips switch A-8 with any
  language change — a reviewer printed it: overprinted or double-spaced
  pages. So with "Line feed after CR" on **Auto** (a host guess standing in
  for a cable, a card and a DIP switch nobody set) the host keeps deciding
  and the guest's A-8 is shown, not obeyed; set to On or Off, it behaves as
  the printer does, the panel says "A-8 changed by the Apple II", and
  choosing a value takes the switch back.
- **A port the ADTPro server used prints again**: starting the server on a
  slot-1 serial port turned the printer tap off and nothing put it back
  until the next launch (already so in 1.3.1). `SuperSerialCard::setTransport`
  now restores tap, cable and mode.
- **Help ▸ Thank you shows a whole ImageWriter II**: Museum Rotterdam's
  photograph (inventory 78017-B, CC BY-SA 3.0, from Wikimedia Commons), cut
  out, in place of a close-up nobody could recognise. Credits in
  `pic/credits/README.txt` and THIRD-PARTY.md.
- Pinned by `imagewriter_techref`, `imagewriter_serial` and
  `imagewriter_soak` (30 pages, 1020 numbered lines through every command
  class, direct and through the cards, with and without the handshake: each
  line once and in order, the same pages at pacing x1 and x8); probe
  `imagewriter_ui_probe`.

## 2026-12-09 — The ADTPro Server: three cables, a window for people who are not specialists, two bug hunts

- **Ethernet and cassette.** The server now speaks ADTPro's UDP protocol
  (`AdtUdpLink`; a real Apple II with an Uthernet) and its audio protocol
  (`AdtAudioCodec`, `AdtAudioLink`: the host's sound output to CASSETTE IN,
  CASSETTE OUT to a sound input — `AudioLineOutput`, `AudioCaptureDevice`,
  on the audio library POM2 already links), with the bare-metal tape
  bootstrap (`2000.62E7R` …). For the Apple II inside POM2: a virtual host at
  10.0.2.65 inside the NAT (`AdtGuestUdpBackend` — the loopback fence is not
  touched) and a line on the cassette deck (`AdtCassetteLine`), both in
  machine time. Tested with ADTPro's own clients in the emulated machine: a
  disk each way, byte for byte, over an Uthernet I, an Uthernet II and the
  cassette ports, and the tape bootstrap on the unenhanced //e ROM
  (`adt_udp`, `adt_ethernet_guest`, `adt_audio`, `adt_audio_codec`,
  `adt_cassette`, `adt_session`). **None of it has met a real Apple II or a
  real sound card**, and the enhanced //e's Monitor reads tapes through
  other code, not tried. `pom2_adt` gained `serve --udp`, `wav`, `unwav`,
  `audio-devices`; three more ADTPro 2.1.0 files ship in `packaging/adtpro/`
  (THIRD-PARTY.md).
- **The window was unreadable; it is four steps now** — the connection
  (cable, which Apple II, port), the disks on this computer, one Start /
  Stop button with the state in words and what to do about an error, then
  what to do on the Apple II, with the lines to type in boxes that can be
  copied. Every term of art has a plain label or a tooltip; ADTPro's own
  wording was checked against its client's source. For Ethernet nothing is
  preselected under "Who may connect": the safe bind makes a real Apple II
  fail silently, the other opens a password-less file server to the local
  network, and neither should happen without the user saying so.
- **First hunt (three reviewers, the engine and its threads).**
  - Nibble copies never worked: the command bytes were the protocol
    document's ($CD / $CC), which contradicts its own letters; the client
    and ADTPro's server both say 'N' = $CE, 'M' = $CD. A single send got no
    answer and every disk of a batch landed in one file.
  - The emulated machine's server claimed none of its volumes, so one image
    could have two writers inside one process, where nothing diverts
    (`AdtVolumeClaim.h`, now shared by every server).
  - A disk sent from the Apple replaced a write-protected image and took its
    notch off; a transfer was accepted without knowing the folder could be
    written, then dropped with a log line. Both are refused at the request,
    as ADTPro does, and a save that still fails keeps the bytes
    (`MediaRescue.h`).
  - `tcdrain` under RTS/CTS with the Apple silent never returned, and Stop,
    closing the window and quitting all joined that thread
    (`SerialPort::drain` is bounded). A VSDrive write that kept failing
    starved every other request; a restart after a refused session load
    served the original file instead of the `.guest-…` copy.
- **Second hunt (ten reviewers, as a user).** A `.2mg` was offered as a
  volume everywhere and refused at every Start — it is served now, its
  header kept. Ticking "Write-protected" on a served file did nothing while
  the UI said it had. A file dropped on the window that the window did not
  take was inserted and booted in the emulator. A VSDrive setup saved by
  1.3.1 vanished from the new window after Stop. A diversion to a
  `.guest-…` copy was said only on stderr. The emulator's own sound went
  down the wire with the tape signal. `pom2_adt` answered every mistake with
  its whole usage, and `wav` / `unwav` replaced any file. And a GCC-only
  `-Wshadow` in `AdtNibble.cpp` would have turned Linux CI red at the first
  push. Pinned by `adt_volumes` and the tests above.

## 2026-12-08 — The AY Keyboard looks like the instrument it is

- **Tools ▸ AY Keyboard is drawn as a synthesiser of the early
  1980s** — a charcoal panel between two wooden cheeks, silk-screened
  section boxes, capped buttons with an LED, three knobs, a fluorescent
  display with the position in seven segments, LED level bars per channel,
  and a keyboard with bevelled white keys and raised black ones. An original
  panel: no maker's name, logo or artwork. Nothing else changed — the
  engine, the formats, the clocks, every control and every tooltip are the
  ones of before; the two tables (registers raw, registers decoded) became
  the REGISTERS display and the CHANNEL MONITOR, the text under the title
  the INFORMATION display.
- **Why a second file.** `aykeys/AySynthPanel.h/.cpp` holds the drawing
  primitives (a knob, a button, a display, a key) and knows nothing of the
  AY chip; `AyKeysEditor` decides which control goes where and what it
  does. Everything is procedural `ImDrawList` — no image, no font — and
  every size is a multiple of the font size, so the panel follows the UI
  scale.
- **Layout.** Sections are packed into rows that wrap with the window's
  width (the channel monitor splits into a section per channel when the
  wide form does not fit); the piano keeps the bottom of the window and the
  panel scrolls above it when the window is too short. At the window's
  first size (820 x 470) a one-chip tune shows every section with no
  scrolling of the panel (INFORMATION scrolls its own text when it is
  longer than the three or four lines it has there). A taller window gives
  its height to the keys first, up to a real key's proportions, then to
  INFORMATION.
- **A load that fails cannot be missed**: the message takes the TUNE
  display's title line, in red, flashing for two seconds, until the next
  load or a click on it — the tune that goes on playing is not the file
  just asked for. It is also the first line of INFORMATION, and a dropped
  file that failed no longer shows its name in the status bar as if it had
  loaded. A title longer than the display scrolls through it.
- **What changed for the hand.** Noise period, level and envelope period
  are knobs: drag (Shift = fine), double-click = the default, right-click
  or Ctrl+click to type the value (applied as typed; Enter or a click
  elsewhere keeps it, Escape cancels), the numeric keypad's + / - with the
  keyboard focus; every knob's tooltip says so. **The wheel steps a knob
  only while it is held** — hovering is not enough, or wheeling the panel
  past a knob would change the instrument — and the main row's - and = do
  nothing: on a PC AZERTY keyboard that - is the 6 key, a note. The
  envelope period knob gives the short periods most of its travel. The
  envelope shape is a small display of the waveform — click for the
  sixteen, drawn. The octave is two buttons around a
  digit. The noise and envelope controls are greyed while their switch is
  off, where they used to be hidden. The piano's lit-key list no longer
  allocates each frame.
- **A pitfall for the next panel**: Dear ImGui 1.92.8 swapped `thickness`
  and `flags` in `ImDrawList::AddRect`, `AddPolyline` and `PathStroke`. The
  old order still compiles when the flag is an enum and the thickness a
  literal — `AddRect(a, b, col, r, ImDrawFlags_RoundCornersBottom)` drew
  every white key with a 192-pixel outline.
- Probe `aykeys_ui_probe` (target `probes`): the window off screen at five
  sizes (one at UI scale 1.5), idle and with a tune playing and a key held.

## 2026-12-08 — The ADTPro Server: one window, a real Apple II or POM2's own, Speediboot tested end to end

- **Tools ▸ ADTPro Server** replaces Tools ▸ Real hardware and the VSDrive
  part of the Super Serial panel: one window for the ADTPro client of a
  REAL Apple II on the host's serial port or of the Apple II in POM2 on its
  serial port (a Super Serial Card, or a //c port), whatever the emulated
  machine has plugged in. A folder the client sends to and receives from,
  two VSDrive volumes, Start / Stop, what the server is doing (a progress
  bar during a transfer), the Speediboot button, and how to start the
  Apple's side — from nothing, or with the ADTPro disk — with the card's
  slot and the Ctrl-A code filled in. Its settings are `adtpro_*`; the old
  `real_hw_*` keys never shipped. A folder chooser (`nativeFolderDialog`:
  AppKit, SHBrowseForFolder, zenity / kdialog) is new for it.
- **Everything ADTPro moved to `src/adtpro/`.** `AdtDiskTransfer` (the
  single-transfer `pom2_adt transfer` / `bootstrap`) is gone: the engine
  answers all of it, and `pom2_adt serve` gained `--dir`, `--boot-baud`,
  `--handshake`, `--speediboot` and `--bootstrap`.
- **The real port's server runs the engine**, as ADTPro's own server holds
  the line ([D] SerialTransport.java @ 3580637b): DTR and RTS asserted
  (POM2 opened every port with them low, for the FujiNet: a Super Serial
  Card on a null-modem cable then saw no DSR, DCD or CTS), RTS/CTS only on
  request, the loader at the bootstrap speed, then — after its last pause
  and a flush of what came back — the run speed (`SerialPort::setBaud`,
  `drain`, `discardInput`, `setHardwareFlow`). Its VSDrive writes are now
  answered from memory and committed by the engine's worker, like the
  emulated card's.
- **The emulated card's server is the whole engine** (`AdtMachineTransport`,
  was `VsDriveTransport`): the card asks the peer for what it sends on its
  own (`SerialMachinePeer::pollToGuest`, once a character time and right
  after each byte), in machine time, and counts its queued answers in the
  back-pressure (`pendingToGuest`). The engine drops what the Apple sends
  while the loader types (ADTPro's `flushReceiveBuffer`: the Monitor's echo
  starts with $C1, an envelope's first byte).
- **Speediboot works on a //e and a //c in POM2, and makes the ADTPro disk.**
  `adt_speediboot`: Ctrl-Reset, `IN#2`, Ctrl-A 14B, the loader, ProDOS and
  the client over the line; Format a blank disk with the client, Receive
  ADTPRO-2.1.0.DSK — byte for byte the original — then power off and on:
  the disk boots ADTPro and its serial client starts. On both machines.
- **The //c's modem port reads DSR active.** POM2 held it inactive (the line
  is the keyboard strobe on port 2, not a cable signal), and ADTPro's
  loader, which sends only while DSR is active, hung at "LOADING MLI:" on a
  //c. It is how //c owners start ADTPro on their machines, so the line
  idles active there ([A] by that use; [D] MAME takes it from the cable;
  [F] the strobe's pulse on a key press is not modelled). Port 1 unchanged.
- **A folder named `ADTPro` hid the Speediboot files on macOS.** The user
  data's disk folder and the package's `adtpro/` are one name on a
  case-insensitive file system, and the lookup took the disk folder. The
  files are found by `grub2.dmp` now, and the disk folder is `ADTPro disks`.

## 2026-12-08 — Piano MIDI files for the AY Keyboard

- **`tools/midi2ym.py` turns a piano MIDI file into a YM the AY Keyboard
  plays.** The player read PT3, VGM and YM, and the owner's music is MIDI.
  The tool writes YM5, interleaved and uncompressed — the very shape
  POM2's own capture writes, so the loader needs nothing new — on one chip,
  three voices. A piano through three square waves needed three decisions
  that are not obvious and are now in the file: the envelope is written in
  dB and turned into a level through the AY's measured DAC curve (the
  4-bit volume is logarithmic, so a decay that is exponential in amplitude
  is a straight line in levels); a note left out for want of a voice never
  comes back later (it would surface half-decayed, seconds after its
  strike), and is counted; and the velocities are lifted so the loudest note reaches level
  15, because a "pp" LilyPond file otherwise peaks at level 10. Default
  clock 2 MHz (the YM convention); `--clock mockingboard-pal` writes for
  the default profile's Mockingboard, which then plays it unrescaled.
  Pinned by `midi2ym` (its `--self-test`). Five public-domain Mutopia
  pieces (Satie, Bach, Chopin, Beethoven, Schumann) converted and loaded
  through `loadTune` compiled alone, outside the tree.

## 2026-12-08 — Real hardware in the Tools menu, a guard that lied under load, a test disk kept apart

- **Tools ▸ Real hardware was in no menu.** The window has been in the panel
  catalog since it landed, so the command palette found it, but no menu row
  ever opened it, while CLAUDE.md and the plan said "Tools ▸ Real hardware";
  the owner looked for it there. It now sits under External control, beside
  the AI control server, and is hidden in the browser (no host serial port).
- **`check_settings_keys.sh` failed at random.** Under `set -o pipefail`,
  `printf "$WRITE" | grep -qxF key` fails whenever grep -q exits at its first
  match before printf has written everything (SIGPIPE): a key that IS
  written read as READ-ONLY (`fujinet_port`, `memory_viewer_state`, now and
  then; 16 runs at once all failed, each on other keys). Membership is
  tested on here-strings now; 16 at once all pass.
- **A test disk the owner used is no longer a red test.** A2DeskTop writes
  to its disk, and `pom2_libretro_desktop` reads the DeskTop at fixed places,
  so a working copy used in POM2 failed it. `tools/fetch_test_media.py`
  now puts the reference of any working copy that differs beside the tree,
  in `test_media_reference/<same path>` (git-ignored, denied to packages),
  and leaves the copy alone — except A2DeskTop, which the owner wants
  ALWAYS put back to the reference (`ALWAYS_RESTORE`): the working copy is
  saved first as `<name>.modifie-<date><ext>` (none if an identical one is
  there), then the reference is written; the desktop scenario does the same
  when it finds the disk changed. Self-test cases added.

## 2026-12-08 — ProDOS and DOS 3.3 on board, a Thank you worth watching, the CPU menu back

- **ProDOS 8 2.4.3 and the DOS 3.3 System Master ship with POM2**, in the
  Disk Library's bundled disks, on the owner's decision; so do ADTPro 2.1.0's
  disks and its Speediboot files (`adtpro/`), for the ADTPro Server to come.
  Sources and licences in THIRD-PARTY.md; the rule of 2026-10-29 ("no
  third-party disk in a package") says so.
- **Help ▸ Thank you** rolls with pictures through the whole credits, each
  beside the people or the project it shows (Wozniak in 1983, the Disk II
  card, the //c, the 6502, the Mockingboard, the Apple-1, the logos of MAME,
  AppleWin, FujiNet and ADTPro, Le Chat Mauve's cat, the author's own
  photographs and Khaibitgfx's illustration of Jim Sather), each credited
  under it; ADTPro and ProDOS 2.4 join the credits. The pictures take less
  room: French Touch's logo is one screen pixel per dot instead of 560 points
  wide. One class loads them (`ThanksPictures.h`), so `MainWindow.h` is back
  under its 2000 lines.
- **Machine ▸ CPU is back.** The realignment of the Machine menu earlier the
  same day (f298f092) took it out while the `cpu_mode_override` setting stayed
  read at every launch: a stored NMOS or 65C02 choice could no longer be
  undone. `check_settings_keys` caught it.
- `tests/imagewriter_smoke_test.cpp` went back under its size ceiling (two
  cases moved to `imagewriter_bounds_cases.h`); `DiskImage.cpp` and
  `ImageWriter.cpp` ceilings lowered to their sizes.
- THIRD-PARTY.md said three photographs shipped, of unknown origin: the
  package carries the whole `pic/` folder, and its photographs are the
  author's (his statement of 2026-10-29).

## 2026-12-08 — Bug hunt: archives, AI control server, small cards, sound cards

Four read-only reviews on subsystems the December hunts had not reached;
[write-up](docs/archive/archives-ai-server-cards-sound-bug-hunt-2026-12-08.md).
Every fix has a test that fails without it.

- **A 716-byte `.7z` no longer takes 530 MB.** Its header named 32 million
  empty files and the LZMA SDK sized its per-file arrays before POM2 could
  refuse the count: the allocator's ceiling was per allocation. The
  directory's allocations now share a 64 MiB budget.
- **A ShrinkIt archive stops at 100 disks or 128 MiB**, like a zip or a 7z;
  it used to write every record into the media cache (3000 files measured).
- **The AI control server refuses `/snapshot/load`, `POST /mem` and
  `POST /cpu` with a 409 while the machine is being rebuilt.** A profile
  switch takes the state lock several times; a snapshot could land between
  two of them, checked against the machine being left. A response's 10 s
  deadline now covers the head and the body together; `/printer/spool`
  names a CCS 7710 as such.
- **SDK: `attachEzColor` gives the card its core's clock.** On a PAL core
  the VDP ran at 59.51 Hz instead of its own 59.92.
- **DAN ][**: replies nobody reads no longer pile up without bound, and a
  record naming an impossible parser state is refused.
- **The SSI263 formant voice keeps its level at any speed** (it was twice
  as loud at ×2) and no longer locks at 0.25 % slow motion; **the S.A.M. no
  longer pops** on a rewind, a Step Back or a session load.
- Restored clock values (ThunderClock+ held instant, No-Slot Clock offset)
  and the E-Z Color's frame counter are bounded; the ROM download summary
  is no longer cut inside the failing dump's URL.

## 2026-12-07 — WOZ track timing in Disk Inspector

- **Timing** shows the native 125 ns intervals between recorded flux
  transitions on a selected 5.25-inch WOZ track, including the interval
  across the end of the revolution.

## 2026-12-07 — Function keys for disks and debugging

- **F1** shows context-sensitive shortcut help in the windowed interface.
  **F2** opens the Disk Library to insert an image or change sides without
  rebooting. The fullscreen game menu and keyboard keep using F1 and F2.
- **F3** pauses or resumes the machine. In the focused Debugger, **F5**
  runs to the cursor on the desktop and **F8** steps over on all platforms.
  Use **F10**, **Ctrl+Alt+F**, or **Alt+Enter** for fullscreen. The kiosk
  shows a pause indicator and lists its function keys in the game menu.

## 2026-12-07 — Shortcut for normal and last emulation speed

- Press **F4** to switch between 1× and the last non-normal speed selected
  since launch, including slow motion and MAX.

## 2026-12-06 — Settings saves preserve readable configs and recovery copies

- Settings saves check the encoded 4 MiB limit before publishing a file.
- Recovery preserves earlier `state.cfg.unreadable-…` copies when their
  timestamps match.

## 2026-12-06 — Cassette exports use separate temporary files

- Concurrent exports to one ACI or WAV destination each stage a complete
  recording. The last successful replacement supplies the file.

## 2026-12-06 — Quick-load undo follows its own window

- Each window keeps its own quick-load undo and redo checkpoint, even when
  multiple POM2 instances use the same numbered saves.

## 2026-12-06 — Disk tools preserve occupied destinations and source images

- Without `--force`, `pom2_disk` preserves an occupied output path even
  when it is taken during the write or holds a dangling symlink.
- DOS 3.3, ProDOS and CP/M extraction refuse an output that points to the
  source image. DOS 3.3 and ProDOS listings use the same check.

## 2026-12-06 — ProDOS host-folder sync detects incomplete volumes

- An invalid block pointer in a sapling or tree file fails the sync and
  preserves the existing host file. A directory link outside the volume
  also reports a failed sync.

## 2026-12-06 — Rewind after a quick resume and pause

- Resuming from a rewound frame commits that timeline before another scrub
  or debugger replay. Pausing before the next capture or shrinking the
  history can no longer expose frames from the abandoned run.

## 2026-12-06 — Disk write-back detects same-date replacements

- Floppy and hard-disk write-back checks the recorded content hash even
  when the file's size and modification date match. An external rewrite of
  the image or its working copy keeps its bytes, and the guest's disk goes
  to a new copy.

## 2026-12-06 — Session save collisions

- The desktop save dialog asks before replacing a destination that appears
  during the save.
- Timestamped quick saves continue to the next free suffix when the first
  99 names are occupied and preserve existing archives.

## 2026-12-06 — Disk rescue copies and notices

- Simultaneous rescues that choose the same filename retry in the same
  folder with another suffix.
- Rescue notices preserve paths containing tabs, line breaks or backslashes.
  Older notices still load.

## 2026-12-06 — Print history deletion

- Deleting a printout keeps the selected filename while pending writes
  finish. A failed write that removes another row can no longer change
  which PNG is deleted.

## 2026-12-06 — Cassette decoding and libretro startup

- The cassette decoder reports a failed checksum when the bitstream ends
  inside a byte. Libretro checks both BASIC records before sending
  `LOAD` and `RUN`.

## 2026-12-06 — Screenshot numbering

- Concurrent PNG exports save under distinct numbers and preserve existing
  captures. Numbering includes PNG and legacy PPM names in any capitalization.

## 2026-12-06 — Passport MIDI recording timing

- The first saved message starts the exported timeline. Ignored MIDI clock
  and system common messages no longer introduce leading silence.
- An in-place bus clock change starts a new timing segment. An observed
  unplug and replug rebases the recording even when the new card reuses
  the address and its tick count has already caught up.

## 2026-12-06 — Browser resume checkpoint recovery

- Each archive keeps the intended run state, including checkpoints taken
  while the tab has temporarily parked the machine.
- Recovery uses the older archive's run state and repairs the marker before
  allowing writes to its other slot. A retry from a linked or embedded visit
  retains the committed checkpoint until it publishes a new one.

## 2026-12-06 — Text editor 80-column file pairs

- Both halves of a save come from the same frame's RAM snapshot. Saves stage
  both outputs and roll back the main half if publishing the AUX half fails.
- When both files of a pair exist, Load validates both as 1 KB, whichever
  half was picked. Standalone legacy 2 KB pages remain readable.

## 2026-12-06 — WAV capture across audio device and ring transitions

- A change in the output device's rate ends the WAV capture at the last
  original-rate buffer. The GUI saves that prefix under a timestamped name.
- Automatic WAV saves use a numbered suffix when another take already has
  the same name.
- Capture positions wrap over the ring's capacity. On 32-bit hosts, long
  recordings continue to drain after the old native counter's limit.

## 2026-12-06 — Input recording saves and playback validation

- Opening a `.pom2rec` preserves an active recording or playback. The
  entry checks run before the session load, so a missing Start or invalid
  initial input levels leave the current machine in place.
- Automatic recording saves use a numbered suffix when the timestamp is
  taken. Publishing the new file atomically preserves earlier captures,
  including when two POM2 instances choose the same name.

## 2026-12-06 — VidHD raster and monitor fixes

- Composite rendering uses the painted frame's text colours. A guest that
  restores white on black partway through the frame keeps the tinted lines
  above the store. VidHD's crisp MIXED text setting also applies outside
  the AppleWin pipeline.
- Panel colour changes preserve the other register's raster history. Both
  histories rebase on a backwards clock jump and discard old stores
  without shifting the remaining entries.
- When a secondary VidHD supplies the border colour, the display uses its
  border dimensions even if another card is the primary video source.

## 2026-12-05 — Disk II: what "DRIVES OFF" clears, read off the schematic

- Sather's "DRIVES OFF forces the control flip-flops to clear" (p. 9-13) had
  two readings and POM2 held its own as [F], from OCR. Settled on the page
  images: [B] Apple's drawing 050-0005-01 rev 01 and Sather Fig. 9.8 — the
  556's MOTOR ON output is the common clear (pin 1) of the 74LS174 at A3 and
  gates the sequencer clock. So all six of its flip-flops clear — the four
  sequencer state bits and the two that synchronise the read pulse — the
  data register stops changing, and the 74LS259's phase latches are NOT on
  that signal. [A] A logic-analyser reading on a real card agrees (AppleWin
  issue #926, 2024-09-28): `$C0E8` does not move the phases.
- POM2 now clears the sequencer (Apple's P6 path and its own) when the 556
  times out, at RESET and at enable; it carried the state bits across a stop,
  as [D] MAME wozfdc.cpp @ f34f0250 does. Phases were already left alone —
  [D] AppleWin Disk.cpp:507-514 @ d3c98bae clears the magnets there, which
  the drawing and the measurement contradict: not to be aligned on. Pinned by
  `diskii_drives_off`.
- **Not taken, the owner's call:** the card's data register keeps its byte
  into the next enable; POM2 still zeroes it there, as MAME does. Holding it
  passed every disk test but moved two raster frames of one corpus title by
  a few cycles of disk timing, and no reference is re-recorded without a
  decision (VALIDATION-008).
- Table 9.1 and the LS259 sentence are on p. 9-11, not 9-12 as cited.

## 2026-12-05 — Paint editor: the Text tool types where you type, and finds your fonts

A review of the fonts of 2026-12-03 (issue #28) as a first-time user would
meet them found eleven defects and little to show the feature existed.

- **Typing went to the tool shortcuts.** After a stamp, or a click on a
  colour or a slider, the text box had lost focus and "LOVE" picked Line,
  Ellipse and the Eraser. With a caret placed, a typing key now goes to the
  text whatever has focus (`TextToolPolicy.h`, `routeTextKey`), Enter on an
  empty box moves down a line, and Ctrl+Z / Ctrl+Y undo and redo a stamp from
  the keyboard — the empty box used to swallow them.
- **Strokes no longer vanish in an HGR colour.** The stamp drew only the
  points already on the colour's column, so a one-point stem on the other
  column was dropped ("l", "i", "!" in a thin font). Every lit point is now
  plotted and the model's own column snap moves it; the preview does the
  same. It only adds points where a stroke would have vanished. The skip was
  deliberate until today.
- Also: the caret follows a page change (HGR 200 is DHGR 100; nothing showed
  before), a GR page says text needs HGR or DHGR, a picture of characters can
  be CP437 (the usual 16x16 sheet typed the wrong letters), a missing
  character falls back the same way in every kind of font, a font whose file
  moved says so once, `.otf` is listed so its refusal can be read, and fonts
  have their own folder (`hgr_paint_font_dir`) instead of moving the
  pictures'.
- **Finding fonts.** The Font list holds the built-in 8x8, **Apple II
  characters** (the running machine's own generator), the last eight fonts
  with their settings (`hgr_paint_font_recent`), the two DejaVu faces POM2
  ships, Load font file…, and **System fonts…** — a search of the fonts
  installed on the computer, by name as you type (owner's request). The scan
  reads file names only, once, bounded; fonts with PostScript outlines are
  greyed with the reason. A font file dropped on the window opens the Text
  tool with it. Size and Weight have presets, a sample line shows the font,
  and **Characters…** inserts what the keyboard does not have.

## 2026-12-05 — VidHD closer to the card; the TODO turned to stabilisation

- **What the card's own documents say, built** ([B] VidHD Manual 1.2 pp. 3-6;
  [B] J. Brooks, comp.sys.apple2, 2018-07 and 2019-10; [C] the published
  firmware 1.15, read for behaviour — none of it is in the tree; the grade of
  each bit is in DEV § VidHD):
  - text, background and border shades are the card's own table (the sixteen
    IIgs colours plus Green P31 and Amber P3), not TN IIgs #63's;
  - `$C022` and `$C034` are followed **along the beam**: a store in mid-frame
    splits the text colours and the border at its scanline (the card draws
    one beam position per bus cycle). One colour pair per frame was POM2's
    guess;
  - `$C06E` pauses the card (its slot's bit, bit 0 always set), `$C021`,
    `$C02B` and `$C068` are latched; NEWVIDEO bit 5 draws DHGR in black and
    white; Super Hi-Res is on with bit 7 alone (the IIgs rule; AppleWin wants
    bit 6 too — both readings written down, every known program writes $C1);
  - the border has the card's geometry (10 bus cycles a side for 40 of
    picture, 40 lines for 1000) in place of a IIgs emulator's;
  - a **VidHD Control Panel** (Devices ▸ Graphics cards, while the card is
    plugged) mirrors the card's: Monochrome, Video Mode, Scan-lines, Wide
    Borders — kept by POM2 — and Text / Background / Border, which are the
    card's registers and are lost at power-off, as on the card. HDTV and
    NTSC/PAL draw in POM2's display mode: the card's own artifact rules are
    firmware tables nobody has read, and the panel says so.
  The session record is `VDHD` v3 (v1 and v2 load). The memory bus's RAM
  path is untouched: `pom2_bench` hashes identical. Left as backlog entries
  with their designs: the text firmware and the 80x45 / 120x67 / 240x135
  modes (DISPLAY-016), the card on a ][ / ][+ (DISPLAY-017), SHR raster
  effects and the language fonts (DISPLAY-018). Ctrl-6 can open the panel
  (`vidhd_ctrl6_panel`, off by default: the guest receives the key too).
- **TODO.md § 0 is "stabilise POM2"** (owner): until the next release nothing
  new is started unless a user asks for it by name; CI green, the owner's
  eyes on what changed, known defects, then the release. The feature tracks
  are set aside, not dropped.

## 2026-12-05 — CRT Settings rebuilt, MIXED text as one choice, AppleWin placement, VidHD citations

- **CRT Settings shows only what acts.** An audit of every control found
  five shown where they did nothing: "Sharp text" and "PAL composite" on
  every mode (they act on the OpenEmulator ones only, the first only on a
  frame that is all TEXT), "Crisp MIXED text" on the table, mono and RGB
  modes and on a PAL //e, Hue live with the CRT effects off outside
  OpenEmulator, and the lower half of Sharpness on OpenEmulator (its decoder
  ignores everything under 0.5: the slider is 0.50-1.00 there). The window is
  now four groups — a header saying how the mode makes colour, Signal (shared
  by every mode), Picture and Glass (kept per display mode) — and the rule
  "which control acts where" is one pure function (`CrtPanelPolicy.h`) the
  window obeys; `crt_panel_wiring` renders each knob at two values on the ten
  modes and asserts the picture changes exactly where the control is shown,
  `crt_glass_knobs` does the same for the glass pass. Hue's tooltip claimed a
  full turn at +-0.5; it is a quarter turn. The shader warning named the CPU
  mode, which has no shader.
- **The window is named "CRT Settings"** (it was "CRT Settings (Composite
  NTSC)"). A window's name is its identity in `imgui.ini` and in kept
  layouts, so every layout text is read through `renameLegacyWindows`
  (`UserLayouts.h`) — `imgui.ini` is now loaded from memory on every host —
  and the window keeps the place its old name had.
- **MIXED text is one three-way choice** (`ntsc_mixed_text` = `default` |
  `coloured` | `crisp`; this morning's boolean `ntsc_mixed_text_sharp`, never
  released, is read once as a fallback). "As this display mode does": the
  signal pipelines colour the band, the table ones draw it crisp ([D] MAME
  apple2video.cpp:767-768 @ caca3844: its "Text color" setting is Off by
  default). "Coloured": every composite colour mode shows the machine's
  picture ([B] Sather IIe p. 8-6) — new in the table modes, where the band's
  dots go through the mode's own artifact table, as MAME's text does
  (:513-521, :557-564). "Crisp": none does. Never on a PAL //e, a mono or RGB
  mode, or under a card's text tint. The defaults' pixels are unchanged (no
  golden hash moved).
- **AppleWin pipeline, closer to AppleWin** ([D] @ d3c98bae, source read, the
  program never run — parity, not hardware). (1) The decoded picture is
  shifted 2 dots left with a 2-sample tail, as NTSC.cpp:766-769 does: the
  decoder's luma lagged the dot stream by 1.6-1.9 dots, now within half a
  dot, so everything painted over it sits at lag 0 and the stripes' own
  2-dot lag is gone. (2) The colour tables are AppleWin's byte for byte: its
  pi is a `float`, which moved one entry in twelve by 1/255 (pinned by
  checksum, `applewin_ntsc_tables`). (3) A frame that ends in TEXT but shows
  graphics is decoded by the AppleWin tables; it fell to the MAME table.
  (4) Lines and columns with no colour are chosen INSIDE the decoder, from
  POM2's burst model, through AppleWin's black-and-white tables — the raw
  dot on Monitor, soft luma on TV, blended with their neighbours — where
  they were repainted sharp afterwards and the row below kept a quarter of
  the fringes painted away. Full-screen TEXT in TV is therefore soft, as
  AppleWin's is. (5) "Idealized" is POM2's own table (Monitor luma, chroma
  x1.6), not AppleWin's VT_COLOR_IDEALIZED: the labels and docs say so
  (libretro: "NTSC saturated colours (POM2)", value unchanged). DEV § AppleWin
  NTSC has one pin table of what is taken and what is not.
- **VidHD: the claims carry their sources.** That `$C022`/`$C034` colour the
  text and the border on a //e is [B] — VidHD Manual 1.2 (Blue Shift, 2023)
  pp. 4 and 6, and J. Brooks, comp.sys.apple2, 2019-10-17 — where the code
  cited only a third party's README. Marked [F] with what would settle them:
  the exact shades, the MIXED band's tint, one colour pair per frame, and the
  crisp band under a tint. The sentence "no evidence the VidHD has DHGR
  monochrome" was false: the manual's p. 6 lists it, with four more registers
  POM2 does not model (`$C021`, `$C02B`, `$C068`, `$C06E`). No behaviour
  changed.

## 2026-12-05 — NTSC: the MIXED band's text is coloured, out of the box

- [B] Sather, *Understanding the Apple IIe* p. 8-16: "Coloring of TEXT
  characters does occur in MIXED GRAPHICS mode because the COLOR BURST is not
  turned off, even during TEXT time" (and *Understanding the Apple II* p. 8-5
  for the ][; p. 8-6 of the first and Appendix G p. G-2 of the second say
  the same, all four re-read on the page images; AppleWin, OpenEmulator and
  izapple2 decode that text in colour, MAME only as an option). POM2 has
  drawn that since 2026-11-28 — but only with **Sharp
  text** unticked, and it is ticked by default: an NTSC machine showed crisp
  white text under its graphics, which the real one does not. Reported from a
  real machine's owner in the first place.
- Sharp text now means what its label says, full-screen TEXT (no burst there:
  a real monitor's picture is crisp). The MIXED band of the composite-signal
  pipelines (OE GPU/CPU, AppleWin) is demodulated with the rest of the
  picture whatever it says. A PAL //e is unchanged (its latch cuts the text's
  chroma); the LUT/MAME pipelines still draw text crisp, as MAME does; a
  machine decoded by the NTSC rules (][, ][+, //c, the //c PAL in a composite
  mode) follows.
- **An option the other way**, at the owner's request: CRT Settings ▸ "Crisp
  MIXED text (no colour, as on PAL)" (`ntsc_mixed_text_sharp`, off by
  default) draws the band crisp and colourless on an NTSC machine too. It is
  not what the machine does — 80-column MIXED text is unreadable through the
  demodulator, as it is said to be on a real colour monitor ([E]: no source
  read for the 80-column case). A card that colours the Apple's text (a
  VidHD's `$C022`) keeps the crisp band its tint is painted on.
- Five recorded hashes moved, all `iie/*mixed*/signal` (the band's dots are
  now in the signal); `colour_burst_pipelines` pins both settings and the
  option; `mixed_band_beam_split` and `display_beam_regressions`, which
  compared the crisp NTSC band pixel for pixel, test the PAL //e's patched
  band and leave out the columns the demodulator's filter mixes at a split.
- **The CRT panel said "OpenEmulator demodulation shader unavailable … fall
  back to the NTSC LUT"** of a shader nobody had asked for yet: it is built on
  the first frame the GPU path demodulates, and a session whose frames all
  went another way had it neither ready nor failed. The warning now shows
  only when the build was tried and failed (`NtscPostProcessor::failed`).
- **`pom2_libretro_desktop` on a developer's machine**: it reads A2DeskTop's
  screen at fixed places, and failed on "did not move the volume icon" once
  the local disk had been used in the emulator (A2DeskTop saves where its
  icons are). The scenario now refuses by name a disk that is not the one
  `tools/test_media.sha256` records.

## 2026-12-05 — A third hunt, ten reviewers, over the day's fixes

- **The Alt rule was about the wrong thing.** The morning's rule kept an Alt
  press from the guest's Apple keys "while a panel holds the keyboard", read
  as ImGui's `WantCaptureKeyboard` — which is also true while the mouse is
  held on the Apple II screen itself. So Open-Apple + click lost the key
  after one frame, and Open-Apple + Reset (the //e cold boot) from the
  Debugger was an ordinary reset. The rule is now "while TEXT IS BEING
  TYPED" (an ImGui text field, or an editor that says its keys are text), a
  level and not an edge, in a state machine of its own (`HostAltKeys.h`): an
  Alt still down when the typing ends presses its key again, and a reset
  takes the physical Alts whatever is being typed. [B] Apple IIe Technical
  Reference Manual ch. 2 "Switch Inputs" (OCR text): switch inputs 0 and 1
  are the Open- and Solid-Apple keys, `$C061` / `$C062`. Pinned by
  `key_chord_policy`, orderings included.
- **Text editor, what the first rewrite got wrong.** Keys typed into the
  page while one of the editor's own dialogs had the focus; a key that
  changed nothing made the next one merge into an unrelated undo step;
  coming back to a hidden tab switched the page and wiped the undo history;
  the national letters followed the toolbar's choice instead of the
  character generator the machine runs (now read off its glyphs: [C] the
  dumps; the correspondence with the national versions of ISO 646 read on
  the ISO-IR registrations 4, 21, 25 and 69, [B]); stale status lines;
  Ctrl+V and a key during a right-drag. Pinned by a new headless test,
  `text_editor_keys`, which drives the real editor through ImGui with no
  window, and by `text_art`.
- **The monitor model.** A frame the JVC model settles on only at its fourth
  or fifth pass was taken for one it never settles on, and showed an early
  state once every 64 frames: the round is now looked for among the states
  themselves. A cut shorter than the fade: the saturation control restarts
  from where the fade stood ([F], no photograph). The forced zero gain on a
  whole PAL text line is gone (the Apple-side chroma cut does the work), and
  the OE demod skips the chroma taps of a line cut in every column.
- **Glow at the picture's edge.** A bloom tap beyond the picture read the
  edge texel again: a line in the first or last column or row glowed about
  4.5 times more than the same line inside. Beyond the edge is black now.
  Past its cost cap the halo stayed round only on one axis: both steps
  shrink together.
- **States across names.** Picking a machine's own CPU in the libretro core
  keeps the named machine, and a state tagged Custom loads into the slotted
  machine it describes (the CPU, memory and firmware checks refuse the
  rest): the released core's states still load.
- **Guards.** `check_libretro_package.py` checks the zip's notices, its
  member list and its links; `check_package_docs.sh` no longer refuses code
  spans, fenced examples and prose, and refuses a few more broken forms; the
  libretro zip is byte-identical from run to run.
- **Tests that could not fail** were tightened (the fade, the AppleWin stripe
  contrast, the delay-line premise), and the PAL monitor choice and the
  cross-colour amount are now pinned in the picture, not as setters.
- **The MIXED band from the other text page, for one frame** (DISPLAY-016,
  found by the differential fuzz, older than this work). With no beam-time
  RAM for the frame — the first with events after a quiet stretch, the one
  after a rewind or a snapshot load — a frame whose PAGE2 throws all go one
  way shows the final page on the whole picture, and that rule counts a
  throw made in vertical blanking; the composite pipelines painted their
  band from `render()`'s state, which leaves blanking throws out: the band
  came from the other page than the graphics rows above it and than the LUT
  and mono pipelines' band. `patchMixedTextBand` now takes the band's page
  from the same rule. Pinned by `colour_burst_pipelines` (it fails with the
  fix taken out: 0 lit pixels on the band under OE and AppleWin).

## 2026-12-05 — A second bug hunt over the day's burst work, fixed

- **OE GPU, MIXED band on a frame ending in TEXT with Sharp text off**: the
  band's text was not kept (the gate read the CPU mode's flag, always false
  in the GPU mode); it now reads `!textSharp`, as the CPU twin does.
- **OE delay line**: a whole PAL text line leaked its chroma into the
  graphics line under it (its cut was a zero gain only, and the gains now
  come after the average); the Apple's text cut is taken out of the chroma
  before the delay line, whole lines included (`demodChromaCut_`). Each
  line's R-Y now enters the average signed by the decoder's switch on that
  line (`LineColour::relative`, every line, killed or not), so a line where
  the switch slips shows half the difference of the two lines.
- **AppleWin Monitor / Idealized stripes**: the scale and the two-dot lag
  apply only to the rows AppleWin's filter painted (not a frame ending in
  TEXT, not a patched MIXED band's rows, where they came out at a third of
  the contrast); Idealized has its own keep, 0.275 (Monitor 0.40).
- **Cross-colour times the monitor's saturation** (`kMonitorSaturation`), in
  both pipelines: it goes through the same colour control as the picture's
  chroma, and stood 1/0.75 too strong against the colours.
- **A cut shorter than the fade** (bursts back before the colour has faded
  out): the saturation control restarts from where the fade stood, so the
  colour climbs back from there instead of going grey ([F], no photograph;
  a first rule that morning let the fade run on under the returning bursts —
  grey still, a few lines later — and a reviewer's probe showed it).
- **Beam view with the beam in blanking** keeps the published frame's
  blanking events (the top lines of a PAL //e were in colour there).
- **The RGB mode with no RGB card** is a composite pipeline for the CRT
  panel's Monitor section and the screenshot's PAL-monitor keys
  (`compositeColourPipeline`).

## 2026-12-05 — The three points the bug hunt had left

- **The stripes are painted outside the state lock.** The LUT/MAME and
  AppleWin pipelines computed the stripes and the cross-colour of a trap-out
  frame in `render()`, under the caller's lock: about 2 ms a UI frame during
  which the CPU worker waited. `finishBurstFrame` now only prepares (the dot
  stream, the 560 domain, the masks); the per-pixel work is
  `paintPendingBurst()`, run by `finishPendingCpuDemod()` like the OE-CPU
  demod, on display-owned buffers. Same pixels (the golden hashes did not
  move).
- **The killer acts after the delay line — in the OE demod too.** With "PAL
  composite" on, the OE demod applied a line's gain before averaging it with
  the line above, so the first killed line kept half of that line's chroma
  while the other pipelines painted it grey. The gain now multiplies the
  average. An inference, not a settled fact: the AN5625N sheet (p. 292)
  draws the colour control before the delay line and the killer detector's
  output, through the line identification, into the delay-line matrix, and
  its sister ICs name the block "DL Matrix / Killer"; what the killer does
  is not described [F]. The other reading — the TDA3560 the burst model's
  analogy comes from kills through its saturation control, before the
  delay line — is written beside it in `Apple2Display_OeDemod.cpp`'s
  header, with what would settle it. One model, one picture.
- **The PAL monitor and the cross-colour amount reach every host**, not the
  desktop window alone — the SDK, the libretro core's options, the headless
  tools and the corpus manifest (DEV § Colour burst per scanline).

## 2026-12-05 — A bug hunt of five reviewers over the 2026-12-04 work, fixed

- **AppleWin pipeline, text dots.** AppleWin demodulates every row of the dot
  stream when the frame does not end in TEXT, text rows included, and only
  the text columns of a line that also showed graphics were repainted, on PAL
  only. So a text line above a graphics picture kept colour fringes (PAL, and
  NTSC lines the killer had cut), and so did a MIXED band row the NTSC killer
  cut with Sharp text off. Worse the other way: on a line where MIXED changed
  mid-line the patched crisp text was repainted from the stream — where the
  band is black — and vanished. Every text dot AppleWin demodulated is now
  repainted from the stream where it carries no chroma, and the band left
  black never is (`finishBurstFrame`, `lineBandCols_`).
- **OE GPU against its CPU twin.** A frame with a MIXED band that ends in
  TEXT, Sharp text on, was demodulated by the GPU mode and not by the twin
  (17 frames in 3 000 of a fuzz): one gate for both. And the band's rows that
  are graphics again (MIXED cleared mid-frame) got no burst treatment under
  either OE mode, whose demod stops above the band: they are treated like the
  painters' rows they are.
- **The RGB mode with no RGB card** paints composite, and ran no burst model:
  it does now.
- **Beam view.** The burst never saw the blanking lines' TEXT edges there, so
  a program holding TEXT over the burst from above the picture had its top
  lines in colour in the debugger's view and grey on the screen. The
  published frame's blanking events are kept.
- **CRT glass pass, two defects of the resampler.** Below a magnification of
  1.25 the vertical filter was the GPU's bilinear on encoded values: one lit
  row kept 0.60 of its light at 349 px wide and 1.09 at 351, and at the
  default window an 80-column picture had its horizontal strokes at half the
  light of a 40-column one. And a card picture taller than the window (216,
  400, up to 1024 rows) was minified vertically with no low-pass: lone
  rasters kept 0.13 to 0.72 of their light by row. Each axis now picks its
  kernel on its own, in light, every tap on a texel centre (1.09 / 1.09;
  0.69 on every row). Pinned by three new cases of `crt_glass_resample`,
  which fail on the old shader.
- **A screenshot's metadata named a PAL monitor on machines that have none**
  (NTSC, a //c PAL, mono and RGB modes): the two keys are written only where
  the PAL encoder's burst is decoded. The CRT panel's Monitor section shows on
  any composite colour pipeline: the two PAL monitors and the cross-colour on
  a PAL //e, the one NTSC monitor (shown, not chosen) everywhere else.
- **Packages: no documentation beyond the README** (owner). The libretro zip
  no longer carries the compatibility audit; its README links to it online.
  LICENSE and THIRD-PARTY.md are the licences' notices, not documentation:
  the web zip and the libretro zip had not both — they have now. The release
  workflow fires on `v` tags only (a bare `1.3.2` would have shipped README
  links to a ref that does not exist), and `check_package_docs.sh` refuses
  the three link forms the rewrite does not handle (reference definitions,
  `href=` / `src=`, a `..` segment).
- **Stale sentences** in a dozen comments and documents (Le Chat Mauve's
  green text, the Eve's latch, the DHGR header, "no pic/ in a package", "the
  full roms tree ships", the glass-pass rules).
- **Left at this step, fixed the same day** (the entry above, "The three
  points the bug hunt had left"): the stripes of the LUT and AppleWin
  pipelines were computed under the state lock (about 2 ms on a frame whose
  every line has its trap out) — now painted by `paintPendingBurst()` once
  the lock is dropped; with the OE demod's own delay line on, the first
  killed line carried half of the line above — the gain now multiplies the
  delay line's average.

## 2026-12-05 — Text editor: click, or just type

- **What a user met.** The tool that takes the keyboard was there (named
  "Type"), but: the editor opened on the page it had last edited, not the
  one the Apple II was showing — typing went to `$0400` in 40 columns while
  the program showed page 2 or 80 columns, and nothing appeared; a key typed
  before a click was a tool shortcut ("PRESS" selected Pencil, Eraser,
  Select); the last cell of the page swallowed every further key in silence;
  an accented letter did nothing, even on a French character set that draws
  it; and on a Mac AZERTY keyboard the Option key that types `[ ] { } |`
  pressed the guest's Apple keys.
- **Now.** The tool is "Text". The editor opens on the page and width the
  Apple II is showing (until a page or width button is pressed), and says so
  when the edited page is not the one on screen. With the Text tool selected
  a key types — at the cell under the mouse, else where the cursor last was,
  else the top-left cell — and a full row goes on to the next; Esc ends
  typing, a second Esc leaves the tool. A click in the character grid types
  that code at the cursor. Past the last cell nothing is written and the
  status line says the page is full. On a French, German or UK character
  set the national letters are typed at the codes that draw them ([C] read
  off the character-generator dumps; the ISO 646 correspondence is not
  re-read, [E]); elsewhere the refusal names the character. An Alt press
  drives no Apple key while a panel holds the keyboard, and an Alt already
  held is released (`KeyChord.h`). Rules in `TextPageModel.h`, pinned by
  `text_art` and `key_chord_policy`.
- **Not built:** a click on the Apple II Screen window placing the editor's
  cursor (not built; the design is UI-024 in `docs/backlog/ui-debugger.md`; today that click gives
  the keys to the Apple II, by design).

## 2026-12-05 — The second hunt, the rest: SDK, libretro, corpus, the glass pass

- **A board is not a CPU.** The SDK gains `Machine::AppleII` (the 1977 ][:
  the ][+ board with the pre-Revision-7 colour-burst gate, [B] Sather,
  *Understanding the Apple II* pp. 8-5, 8-11; [F] which model has which
  board revision) and `CoreConfig::burstBoard`, so a ][ with a 65C02 named
  through a custom machine keeps its own burst gate — in the libretro core a
  Processor override on "Apple ][ (1977)" used to draw with the //e's.
  Re-picking a machine's own CPU in the libretro core now keeps the named
  machine (it made a Custom one), and a state tagged Custom loads into the
  slotted machine it describes — so a savestate of the released core made
  with the machine's own CPU forced still loads (the CPU, memory and
  firmware checks refuse the rest; pinned by `pom2_core_harness` and
  `libretro_machine_profile`).
- **Bloom skipped texels.** One tap of the glow was two texels on a 560-wide
  picture: the halo of a thin bright line was striped, and at larger radii
  separate ghost copies (`0 25 0 16 0 7` beside a white column; now
  `13 12 10 8 6 3`). Each tap now covers its whole step. A 280-wide picture
  at the default radius is byte-identical. Pinned by `crt_glass_resample`.
- **The RetroArch shaders have the desktop's resampler** (they kept the one
  of before 2026-12-04 while the README said "the same code").
- **Corpus and tools.** A manifest that names no `cross-colour` /
  `pal-monitor` takes the SDK's own default instead of a copy of it; a
  second such line in a title is refused. `check_package_docs.sh` no longer
  writes into the caller's git index when run from a hook, and refuses
  unquoted `src=` / `href=` values and images pointing at a blob URL.
- **Known limit, written down and not changed:** on a HiDPI screen the glass
  pass renders at the widget's size in points — half the physical
  resolution each way — and is stretched; the presets were tuned at that
  size (DEV § Glass-pass rules).

## 2026-12-05 — PAL //e monitor: the four open points of 2026-12-04

- **The inverted colour's three lines.** Cut by the killer or by a recharge,
  the JVC model's colour now FADES over 6.5 lines (`kCutLines`) instead of
  ending on the line. The fourth measured transition is met (3.2 lines for
  the photographs' 2.7-4.2; 0.5 before), the three others are unchanged to
  the hundredth, and a 15-line lead now leaves a trace of colour on the first
  visible line where 16 leaves none — the report that 15 does not suffice.
  Why this and not the saturation voltage falling (tried 2026-12-04 and again
  today): the fade is a quantity of its own, the voltage still restarts from
  the bottom, so nothing else moves; every constant can move by 5 % and the
  four TRANSITIONS hold (the 16-line kill sits on its edge: `kIdentLines`
  x1.04 breaks it — DEV). Fitted, graded F.
- **A burst pattern the monitor does not settle on now crawls.** TEXT on
  every third line gave a picture standing still on one instant of a walk
  that takes seven frames. The frame shown is now its own step of that walk,
  by the emulated frame's number (`monitorLineChroma`'s `frameIndex`): a
  frame painted twice is the same bytes, a settled pattern is read exactly as
  before. Pinned by `colour_burst`.
- **Saturation 0.75** (`kMonitorSaturation`, 1.0 before). The owner's eye
  had found the tube less saturated; the bars' reflection in the monitor's
  bezel, fitted with the encoder's own colours, a tube gamma and a veil,
  puts the least error at 0.72-0.80 — with 0.4-1.1 inside 1.5 times that
  error, so it is an estimate, graded as one. The CRT panel's Saturation
  slider multiplies it. Every PAL //e colour changes: the recorded hashes and
  corpus frames were re-recorded.
- **AppleWin Monitor / Idealized: the stripes were in the wrong place, not
  too strong.** Those sub-modes keep part of the dot pattern in their own
  luminance, two dots late: 0.40 in Monitor, 0.275 in Idealized (its chroma
  boost and RGB clamp eat some; its own constant since the second hunt of
  the day). The stripes of a trap-out line, added whole and in the dot
  stream's place, mostly cancelled it (a swing of 0.13 for 0.39 elsewhere).
  They are now the missing part only, two dots to the right (swings 0.33 /
  0.31 for Monitor / Idealized), and only on the rows AppleWin's filter
  painted — not on a frame that ends in TEXT, nor on a patched MIXED band's
  rows. The note of 2026-12-04 said "too strong" from the filter's
  gain without its delay; a measurement in `colour_burst_pipelines` replaced
  the computation.
- **Not changed: the three hue residuals.** A fourth attempt, both axes
  moved in the inverted lock, improves three bars and worsens the fourth
  (rms 7.3 for 10.5) with no mechanism behind it — DEV.

## 2026-12-04 — PAL //e: the dot pattern in the luminance of a coloured line, in every pipeline

- **A PAL //e line that keeps its colour with the luminance trap out was a
  flat colour in the LUT/MAME and AppleWin pipelines.** The trap follows GR as
  it stood at the line's sync (Sather Fig. 8.6), so a line whose sync saw
  text keeps the 3.56 MHz dot pattern in its luminance; on a tube the stripes
  go through the gamma and the colours come out brighter and paler. The OE
  pipelines drew them; the others did not. They now add the same stripes to
  the colour they paint (`finishBurstFrame`), and on a test picture the
  result is within a few percent of photographs of a real PAL //e
  (luminance x1.15-1.22 against x1.16-1.28).
- **The stripes' contrast is one constant for every pipeline**,
  `kTrapOutStripeContrast` (`BurstMonitor.h`), and it is 0.6, the middle of
  the measured 0.44-0.74, where the OE demod's 1-2-1 kernel gave 0.5.
- **The PAL decoder's colour recovery now follows the photographs.** After
  lines whose short bursts lock the decoder inverted, normal colour came back
  5 lines early and the inverted colour ended at once. No single-pole
  detector fixes that (ten variants tried, and why, in DEV). The mechanism
  was in the maker's patents: the identification is a Schmitt trigger that
  **recharges** the killer's capacitor and toggles the flip-flop only when
  the recharge ends (JP H06-083456, US 4,300,155 — by analogy, neither names
  the IC), the colour muted meanwhile. Three of the four measured transitions
  are now within half a line (10.4 / 7.4 / 15.4 against 10.2 / 7.5 /
  14.9-16.1; before 8.5 / 8.5 / 10.5); the fourth is not — the inverted
  colour still ends at once where the photographs hold it about three lines
  (a saturation that falls over nine lines met it, but broke the kill time
  at a 5 % change of any constant, and is out). Eight fitted constants,
  graded F, in `BurstMonitor.h`. A first version of the day let the inverted
  colour back for eight lines during the recharge; the reviewers' pass found
  it.
- **The monitor is a choice** (CRT Settings ▸ Monitor). A PAL
  //e picks between the JVC TM-1010PN — measured for POM2, the default — and
  the **Philips CM8802**, the rules the author of AccurApple drew from his
  own monitor (restated from his description, graded D; key `pal_monitor`):
  a killer that answers for the whole frame — too few burst lines, or an odd
  number without one — where the JVC answers line by line, and any burst
  counts, however short. An NTSC machine shows its one monitor, the AppleColor
  Composite Monitor IIe (GSSquared's fit). Same ordinary picture on all.
  The research behind it is in DEV: the CM8802's TDA4510 counts fields (its
  data sheet), the AppleColor IIe's chroma IC is not known. Pinned by
  `colour_burst`.
- **Cross-colour is drawn, and its amount is a CRT setting.** The fine
  coloured texture of a PAL //e line whose luminance carries the dot pattern:
  that pattern, at 3.56 MHz, demodulated against the monitor's 4.43 MHz
  reference (0.742 cycle further on each line, through the delay line). No
  mean over a bar, nothing on a flat area; every colour pipeline. CRT
  Settings ▸ Monitor ▸ Cross-colour (`pal_cross_colour`, 0-1, default 0.5):
  its strength on a real monitor was not measured, so it is the user's.
- **Le Chat Mauve colours, four corrections from the documents.** The
  Video-7's 160-wide mode fills the 560 dots, two codes per byte (its patent;
  POM2 followed MAME's 480 between margins). The Eve's green text is palette
  code 12, not a green outside the palette. The RVB Graph palette is
  recomputed from the resistors it cites (twelve entries were one or two
  counts off). The two greys' labels were swapped. DEV § Le Chat Mauve lists
  what was checked right and what stays open.
- **Tried and not kept:** the encoder's V/U ratio at 2.0 (better on the
  rarely seen inverted pictures, worse on the normal ones; DEV § PAL colour
  encoder).
- **A window narrower than 560 pixels averaged the picture's columns in
  encoded values, not in light.** The CRT pass's minification box gave code
  128 for a 1-on/1-off dot grid — 22 % of white's light, where the grid at
  full size gives 50 % — so the brightening above vanished in a small window,
  and 80-column text and DHGR single dots dimmed when minified. The box is now
  exact (each column weighted by its coverage) and taken in light at gamma
  2.2 — and, after the second review of the day, on every sampling path:
  the magnifying ones interpolate in light too (with only the minifying one
  changed, a striped line was at 50 % of white's light under 557 pixels and
  31-36 % above). `crt_glass_resample` checks the averaged level (measured
  184-186, 16 codes of residual swing). With CRT effects off the frame is
  still point-sampled.
- **The monitor the PAL decoder is fitted to has a Panasonic AN5625N, not
  a TDA3560.** Its service manual was found (JVC No. 51180, schematic p. 12):
  the IC, and its external constants — 159 lines on the colour killer's
  filter, where the model's fitted integrator is 4.9. The Philips quotations
  in `BurstMonitor.h` and DEV are regraded as an analogy from another
  maker's IC; the AN5625N's data sheet describes neither its killer nor its
  identification, and the passive RC alone does not explain the monitor.
- **A killed line whose trap is out has one contrast in every pipeline.**
  The LUT/MAME and AppleWin pipelines painted it as the raw 1-bit dot stream
  (contrast 1), the OE demod through the monitor's luminance response (0.6):
  they now all use the latter.
- Two recorded corpus frames moved, both in `dix-auto`, both re-blessed after
  comparing old and new row by row: `scroll-scroll-scroll` (the last five
  lines under its TEXT band, a few codes of chroma) and
  `crazy-cycles-hgr-left` (the same black-and-white picture, its stripes at
  the 0.6 contrast). Ten golden hashes re-recorded for the same reasons
  (`display_golden_hash`, `purplesoft_eve_screens`).
- **Two reviews of the day's work, eight reviewers, every finding checked
  against the code before it was fixed** (`docs/audits/BRIEF-bug-hunt.md`).
  Besides what is said above: the cross-colour cost 6.6 ms a frame under the
  state lock (a table and one demodulation a line now); the CRT panel
  offered the PAL monitors on a //c PAL, which has none of that circuit; a
  value typed into the slider could reach the renderer as a NaN; the
  packaging guard failed at random (a closed pipe under pipefail) and
  accepted a comment for a command; the Windows zip and the DMG carried no
  notices; a test promised a hand-computed check it did not make.

## 2026-12-04 — A package's README no longer links to files the package does not have

- **Every relative link in a packaged `README.md` was dead.** The three
  packagers (the CMake `install()` rules behind the AppImages and the .deb,
  `package_windows_release.bat`, `package_macos_release.sh`) copied the
  repository's Markdown as it is, and a package has no `docs/` or
  `libretro/` — `pic/` ships as application data, but not where the README
  sits on Linux or macOS: the whole Documentation section, the user guide,
  the command line, the debugger guide and (there) both screenshots pointed
  at nothing. Reported
  from the Windows zip by a user who went looking for the command line
  (2026-12-03). `packaging/package_docs.cmake` now writes the copies a
  package takes, with those links made absolute on the release's own tag
  (`…/blob/v<version>/docs/USER-GUIDE.md#command-line`), so they open the page
  that matches the binary. The repository's files are unchanged — there the
  relative form is the right one. **Why a rewrite and not shipping `docs/`:**
  the links do not stop at `docs/` (`libretro/README.md`, `CONTRIBUTING.md`,
  and from `DEV.md` into `tests/` and `tools/`), and every document shipped
  brings its own links; only the rewrite closes the set. Guard:
  `tools/check_package_docs.sh` (ctest `package_docs`, CI step before the
  build), which also checks that every rewritten link names a path that
  exists.
- **A package no longer ships `CHANGELOG.md`, `DEV.md` or `TODO.md`.** The
  AppImages and the .deb carried all three (3 MB), the Windows zip the
  changelog (1.7 MB). The README's links to them are URLs now, so they stay
  online; a package keeps `README.md`, `THIRD-PARTY.md` and `LICENSE`. The
  same guard refuses a packager that takes one of the three again.

## 2026-12-04 — Two more hunts on the core, FujiNet against a real peer, POM2 as the host of a real Apple II

Rounds two and three of the hunt below (ten more slices: storage, Disk II,
SmartPort, the Z80 cards, the network cards, the debugger and replay), then
two reviews of the fixes themselves — which found seven regressions in them,
all fixed here. Same brief (`docs/audits/BRIEF-bug-hunt.md`), same rule: a
finding is checked against the code, and against its source, before it is
fixed. 562 tests.

### The machine held, started and stepped

- **A hold that decided "stopped" lost to one that did not.** The run/stop
  answer now travels with the holds (`releaseMachineHold`'s `decidedStop`) and
  the last one out applies it. The boot's own start (`runAfterBoot`) waits for
  a pending rebuild and for the holds, where it used to start the CPU under
  both.
- **A queued Step could be claimed twice**: the claim is a compare-exchange.
- **`--speed` far above ×16 paid for sound nobody could hear**: every source
  rendered k times the samples and threw them away. Past ×16
  (`kHostPacingSoundCeiling`, a judgement, [F]) k is 1.0 for sound, as under
  MAX; the machine's own time is untouched (`budgetIsUnpaced`).
- **A breakpoint on the instruction after WAI / STP was skipped**: the halted
  CPU's idle steps and its arrival there were one case (`noteHaltedIdle`).

### Disks and data

- **The //c+'s 3.5" swap wrote the outgoing disk under the state lock**, and a
  disk whose last save failed at that moment was dropped. It goes through the
  eject rounds (`eject35Round`) and, failing that, the rescue copy
  (`rescueOnboardDisk35`). A first version of the restart test looked at the
  wrong mount; the review caught it.
- **A rescue copy was written for a disk that had been saved**, and a `.woz`
  mounted on a Liron unit was routed as a block image.
- **A 5.25" WOZ 2 mounted in a 3.5" drive as a blank, writable 400K disk**,
  and a guest write was saved into the user's 5.25" capture: "one side" was
  taken for "3.5\"". A WOZ must say disk type 2 ([B] WOZ 2 reference, INFO).
- **A block image POM2 itself had rewritten was "changed by another
  program"** at the next mount: the stamp of the previous mount outlived it.
  The stale stamp is forgotten when the file is read — unlocked, in
  `Block512Backing`'s phase 1; the first fix did it under `stateMutex`.
- **RamWorks from the SDK wiped the aux memory and then refused the count.**
  It refuses first.

### Disk II

- **A WOZ write longer than a revolution recursed once per revolution**; it
  keeps the last revolution's window, iteratively.
- **Q6 and Q7 are kept when the motor comes on.** They are an LS259's
  latches and follow the CPU with the drive off ([B] Sather, *Understanding
  the Apple II* pp. 9-12, 9-14, read from OCR); MAME clears them there, and
  POM2 did: a Q7 set with the drive off left the sequencer in READ states
  with the write gate open, and it laid a periodic pattern on the disk. A
  deliberate divergence from the grade-D source.
- RESET selects drive 1 ([B] Sather Table 9.1 note 1; AppleWin and MAME
  agree). A write window open across a head step is committed before the
  step — it landed on the track the head arrived at — and one that closes
  with no bit written still erases (`commitInFlightWrite(evenEmpty)`). A
  session's Disk II record is bounded before it is believed.
- **An empty drive under the "protected" write default** read protected
  again — the first round's fix forgot the policy: the sense is phase 1, or a
  loaded and protected disk, and nothing else. Pinned `diskii_write_window`,
  `diskii_empty_drive`.

### SmartPort

- **A frame cut by REQ falling is kept, not cleared.** The first fix cleared
  it; the UniDisk 3.5's own ROM does not ([C] drive ROM `$EC08`, `$EAF0`,
  `$EAE4`, `$EA96`, `$EA9E`, `$EAD5`, `$EAFD`, disassembled for this). What
  was wrong was `active()`, which counted received bytes with REQ low and kept
  the bus claimed.
- **The chain's numbering is the guest's**: a unit is numbered when the
  firmware's INIT reaches it, not when the host looks. The snapshot (v5)
  carries the chain and says "not numbered" (`$FF`) where that is the truth —
  the first version recorded the host's lazy cache and three session tests
  failed on it.

### Z80 cards

- **ALS CP/M Card**: its tick is φ1 / 16384 and raises /IRQ, read off the
  schematic ([B] mildstorm/TheCPMCard), so CP/M Plus's clock now runs 4 %
  fast, as on the card. The Z80's interrupt acknowledge is its own bus cycle
  (`z80IntAck`).
- **Step executes exactly one Z80 instruction** on the bus masters
  (`dmaStepOne`); a Step Back lands on the same phase it left (`dmaPhase`).
  The landing's run-up, which rebuilds the video log, now ends on its
  frame's phase too, not on the first instruction of the frame's cycle.
  The gap listed here as not closed was latent, not seen: no frame a run-up
  can reach stands past the first boundary of its cycle, and at stock speed
  or faster the instructions that share a cycle touch only the card's RAM.
  Pinned: 40 Step Backs on the ALS card, each with the forward run's video
  log (`card_snapshot_contract`).
- The BDOS call stack of the OS trace is per Z80: two cards mixed theirs.

### FujiNet, against FujiNet-PC 1.5.2

Run for the first time against a real peer (firmware v1.5.2, a42569f): ten
devices enumerated, the guest booted CONFIG from unit 1, 117 calls, no
timeout. Then, with the card in slot 5: a CONTROL from the guest ("mount
all") mounts a writable volume, a BASIC `SAVE` onto it reads back from the
host file, 24 bytes written to the PRINTER unit reach the peer's output
file, and OPEN / STATUS / READ on the peer's `N:` bring back an HTTP body
intact. A TNFS mount with a real server, the MODEM unit and the USB
transport with a real device are still untried. What the reading and the
run found:

- **The last device of the chain was dropped**: the firmware answers its
  INIT with `$FF` (end of chain), which POM2 read as "no device" — a
  FujiNet's MODEM never appeared ([D] fujinet-firmware `iwm.cpp` handle_init
  @ v1.5.2). A payload above 767 bytes, the peer's own buffer, was sent on;
  unit 0 and an unknown unit are answered by the card.
- **The peer's MODEM could dial out from the host**, past the loopback fence.
  `uthernet_allow_loopback` false closes it, by name or by type — and closes
  every unit while the chain is still unknown.
- `N2:`–`N8:` were not forwarded to the peer's network units; a reset blocked
  the CPU thread on the socket, under the state lock, and left POM2's own
  `N:` connection open. The TNFS client failed a whole fetch on one `EAGAIN`
  (it waits the back-off the server names), and on Windows its 5 s socket
  timeout was 5 ms (Winsock takes a DWORD, not a `timeval`).
- `--fujinet-slot 7` on the command line printed "slot taken" for a slot the
  same command line had just freed.

### The network cards and VSDrive

- **VSDrive wrote into a file it no longer recognised** (replaced under it by
  another program). It writes only into the file it opened; its range checks
  read the image in memory, not the file. A file another program changed or
  removed is left as it is and the drive is diverted, as a floppy's or a hard
  disk's mount is: the guest's whole volume as it stands in memory —
  including the writes the emulated Super Serial Card had acknowledged but
  not yet committed, which used to be lost — goes to
  `<name>.guest-<timestamp><ext>` beside the image (or the host's rescue
  folder), and every later write follows it there; the log names the copy,
  and the settings reopen it. A copy that cannot be written is logged as an
  error and retried, and stopping VSDrive saves the volume a last time.
- The W5100 refused the guest POM2's listener ports from a fixed list of
  defaults, so a guest could LISTEN on an AI control port that had been
  moved; the list is the ports as configured. Its AppleWin citations are
  pinned at `d3c98bae`, the Ctrl-Reset path included (`Utilities.cpp:583-606`
  → `CardManager.cpp:286-292` → `Uthernet2.cpp:1362-1371`).
- `$POM2_AI_CONTROL_TOKEN` reached the `--ai-control` flag only; it now wins
  wherever the server starts.

### POM2 as the host of a real Apple II (new)

`pom2_adt serve --port DEV volume.po` and Tools ▸ Real hardware: the VSDrive
block protocol POM2 already serves to its emulated Super Serial Card, on a
real serial port, so a real machine sees host images as two ProDOS drives.
A half-sent request is dropped after a second of silence — measured as time:
the first version counted loop turns, and a port that returned at once with
nothing dropped a request still arriving. Plan and what is left (whole
diskettes, bare-metal bootstrap) in `docs/adt_server_plan.md`. **Not tried
on real hardware**: `adt_server` drives it through a pseudo-terminal.

- **The emulator could mount a file the server was serving** (only the
  reverse was refused, at Start), and in one process nothing caught it
  afterwards: the server's block writes are recorded as this process's own,
  so a drive's commit took them for its own and wrote its view over them.
  The server now claims its volumes (`ServedMediaFiles.h`) on the UI thread
  at Start, until it stops: "one image, one drive"
  (`imageMountedElsewhere`) refuses a served file on every mount path that
  obeys it, read-only volumes included, the error naming the Real hardware
  server, and a slot rebuild's restore empties a drive that took one back.
  The claim is also a media file lock, so another POM2's window and
  `pom2_adt` refuse to serve it, and a second lock that says "served": a
  POM2 window refuses to mount what `pom2_adt` or another window serves
  (two windows may still share a mounted image). The //c+'s on-board 3.5"
  drives refuse a served file in `mount35` itself, and a Disk II mount from
  the AI control server asks again once its image holds its claim, so a
  Start landing in between is seen. Pinned `adt_server`,
  `served_media_mount`.

### Smaller things

- Replay: the Mockingboard no longer captures AY writes while a recording
  plays back; the control-flow trace is per CPU.
- An ALTCHAR thrown during HBL took effect at column 1, and byte 0 of the
  line kept the old character set ([F] its placement is unmeasured). A line
  whose last video event sat at column 40 produced an empty segment that
  re-phased a DHGR line in the composite path: hue off by 90°.
- A crafted session could make the E-Z Color's VDP loop 2^31 times under the
  state lock; its three counters are checked before it takes anything.
- **Printer sound under slow motion**: at 0.1 % a grain's filter is designed
  at 48 MHz, and float coefficients put a pole outside the unit circle — the
  carriage-return high-pass ran to infinity and the bus clamp made that
  +1.0 on every source. The biquad is in double.
- Windows MIDI: a SysEx's "25 s" wait counted 1 ms sleeps that last 15.6 ms
  each, and a buffer still with the driver at the deadline was freed under
  it (`midiOutReset` first). Compiles under MinGW-w64 with no warning;
  **never run** (no Windows host here).

### Not closed

- The ADT server has not met a real Apple II, nor the Windows MIDI fix a
  Windows machine.
- The served-file fence across processes rests on advisory lock files:
  with no lock folder, or two user sessions, both sides divert to their own
  copy instead.
- SoftCard DIP switches and the ALS's bank-0 map (PROM U26 undumped) are not
  modelled.
- Owner's calls: the ×16 sound ceiling, the modem fence against a mandatory
  token, and `DiskImage.cpp`'s ceiling, which can come down.

## 2026-12-03 — Bug hunt on the core, and the references brought up to date

Five reviewers over the CPU, the memory, the worker loop, capture/restore and
the bus, then three over MAME, AppleWin and the other emulators; they changed
nothing, and each finding was checked against the code before it was fixed.
The brief they were given is now `docs/audits/BRIEF-bug-hunt.md`. Nothing a
guest's own timing could crash was found; a crafted session file could (the
E-Z Color's restored counters, below). What was:

- **Two scripted sequences holding the machine at once**: the first to let go
  restarted the CPU under the other (`MachineHold::resume`). A leaving hold
  now hands its run to the last one. `bootFromSlot` respects a hold too.
- **`eject35` wrote the whole 800 KB image under the state lock** when the
  guest had written during the unlocked commit; it starts over instead (two
  restarts, then inline as before).
- **`setRamWorksBanks` kept the selected bank and called it bank 0**; the
  SDK's header promised a wipe. It wipes, and refuses a count the aux slot
  cannot take.
- **A half-track write on a sector or nibble image replaced the track beside
  it.** It is no longer stored: a straddle-erase head trims the edges of the
  two tracks and replaces neither ([B] Shugart SA400 manual § 2.5). The
  written width is [F]; a WOZ keeps half tracks, as before.
- **An empty Disk II drive read "write-protected"** on two of the card's
  three paths. Measured on a real card and drive, it reads write-enabled
  ([A] tomcw, AppleWin issue #1433). `diskii_empty_drive` pinned the old
  answer on an unsourced picture of the sensor. The //c's own drive is [F].
- **6522: PB7 froze with a T1 latch of 0 in free-run mode** — an old MAME
  guard, itself inferred from emulated audio. Four data sheets and the MOS
  die trace make no such exception. T1's counter, period and interrupt are
  untouched, and no French Touch title sets ACR.7 (they write `%01000000`).
- **SN76489: the noise output kept its old level after an R6 write** until
  the next shift (up to 16 ms); it is the register's last stage and drops
  with it ([B] TI data sheet, a die photo, MAME 0392dc17).
- A session rebuild that failed after the outgoing machine was gone left new
  cards on the old core: it now cold-boots the new configuration and says
  so. A Step Back whose frame does not restore puts the present back.
- A halted CPU's idle steps were counted as instructions by the debugger; the
  Z80 bus masters presented their advance one instruction late to the cards'
  per-step sync; the control-flow trace ring was shared by every 6502; a
  paste hold could release early after a rewind; a wrong-size ROM on a //e
  kept the previous machine's `$C100-$CFFF`; a queued Step could be eaten.

**Grades raised.** The PAL //e clock has a measurement: 1 015 650 Hz on a
logic analyser, a 16-period long cycle every 65 (AccurApple's captures) —
POM2's constant is 25 ppm below it. TRIBU and MAD EFFECT are [A], not [C].
The W65C02S data sheet now backs the 65C02's D flag at reset and interrupt.

**Pins.** MAME's latest release is `mame0289`: 53 citations of files
unchanged since `mame0287` moved to it; POM2 was already ahead of that
release on video, the //e, the SCC, the 6522 and the 6845. AppleWin's
`NTSC.cpp` line numbers counted non-blank lines only and designated nothing
upstream: renumbered at `d3c98bae`. izapple2 never had a `dan2.go`.

**The rule about grades changed**: a higher grade is presumed right, not
proved right — a data sheet can be wrong, or misread from a poor scan. And
about thirty comments described code that was no longer there; the doc
describes the code that exists (`CLAUDE.md`, the brief's § 5).

## 2026-12-03 — The Disk Inspector: a 3.5" disk's contents and its flux

A `.po` or `.2mg` was drawn as its empty nominal layout, the same picture for
every disk. A 3.5" disk now has the two pictures the other kinds have: what its
sectors hold (tick *Contents*, the default: the hard disk's colours, legend and
file names, on the disc) and its flux, as a 5.25" disk. A block image's flux is
what POM2's drive writes for its blocks; on a WOZ or MOOF the sectors are found
where the capture has them. Both follow the guest's writes. A volume that is
not ProDOS (DIX) is coloured by the variety of its bytes instead of grey, on a
hard disk too. The capture no longer takes the machine lock for 160 tracks at
once: eight a frame are copied, the rest is done unlocked. Pinned by
`disk_head_trail`, which decodes the synthesised tracks back and checks the
located sectors against the tests' own encoder.

## 2026-12-03 — The Disk Inspector: a hard disk's structure, and a Fade slider

- **A hard disk shows what is on it.** Its block map was one flat slate until
  the guest read something. Each block now has the colour of what it holds
  (boot, directories, bit map, indexes, files by kind, free space) and a
  brightness from the variety of its bytes; a legend counts them and the
  tooltip names the file. A volume that is not ProDOS shows its contents only.
  The scan reads through a peek, not `readBlock`, which is the guest's access:
  it would have lit the map and started the disk turbo.
- **Fade slider**: how long a read or a write stays on the picture, 0.25 to
  60 s, kept between runs (`disk_inspector_fade`). Pulling it up brings back
  marks already faded, so the time map now keeps the turbo's changes of rate
  for twice the longest fade, not twice 3 s.
- The transitions scale is drawn only when a floppy is shown.

Pinned by `disk_head_trail` and `disk_inspector_devices`; probe
`disk_inspector_ui_probe`.

## 2026-12-03 — Your own fonts in the Paint editor, and no more blinking notice

- **The Text tool loads fonts** (issue #28, bRubble6502): TrueType, BDF, or a
  picture holding a grid of characters, with a size and a weight for TrueType
  and the cell grid for a picture. The typed text shows on the page as it will
  be drawn before it is stamped. The TrueType reader is POM2's own and bounds
  every read: stb_truetype, which Dear ImGui carries, warns against untrusted
  files, and a damaged font would have crashed the running machine.
  `paint_font` feeds it every truncation and a byte sweep under the sanitizers.
- **Accented letters in the built-in font.** The Text tool read its UTF-8 input
  byte by byte, so an accented letter came out as two unrelated CP437 glyphs.
- **The toolbar's colour / black & white button sets the Paint editor too**: its
  canvas follows the screen; *View ▸ Colour* still changes it alone.
- **The "page is no longer on screen" notice left the Paint and Text editors**
  (owner). A program that alternates its pages (HGR/HGR2, DHGR/DHGR2) made it
  blink. The opt-in *Keep this page on screen* and its steady line stay.

**v1.3.1 marker** — 2026-12-03. Release notes: [v1.3.1](docs/releases/v1.3.1.md). Libretro core released with it: [libretro-v1.3.1](docs/releases/libretro-v1.3.1.md).

## 2026-12-03 — A sixth round: ten hunts that also fix, one after another

Ten agents, each alone in the tree, each hunting one area of the entry below
and fixing what it confirmed with a test that fails without the fix. Two of
the findings were regressions of 2026-12-02 that never reached a release.

### Regressions of the day before, caught before the tag

- **A Ctrl-Reset could send a Liron unit's reads and writes to another bay's
  disk.** Since an empty bay stopped taking a chain number, a disk put into an
  earlier bay after the boot took unit 1's commands after a Ctrl-Reset: the
  reset cleared the numbers, and the card's firmware sends no INIT after a
  RESET (measured with the real EPROM: one READ, no INIT, the bytes of the
  wrong bay). A Ctrl-Reset now keeps the numbers; only a power cycle forgets
  them. Pinned by `smartport_liron_parity`.
- **A session with an empty Liron card did not load in 1.3.0.** The firmware's
  presence probe starts both of the card's mechanisms at every boot scan, so
  their records carried the new angle tail (227 bytes for 1.3.0's 211), and
  1.3.0 compares that record byte for byte. The angle is no longer written
  for an empty drive, nor for a Liron with its bus responder on. Pinned at
  firmware level by `smartport_bus_handshake`.

### Disks and data

- **A disk that still cannot be saved when POM2 closes is no longer lost.**
  When the last save fails — a full or read-only volume, an image file
  deleted, renamed or held by another program, a hard-disk image that is
  gone — the medium's last owner writes the guest's whole disk to a rescue
  copy, `<name>.guest-<timestamp><ext>`, beside the image or, when that folder
  cannot take it, in `<user data>/unsaved-media/`. It never writes over an
  existing file and never touches the image (`MediaRescue.h`). The next
  desktop launch shows once which disks were kept and where, with a button
  that opens the folder; the command-line runner and the libretro core report
  the copy in their log. Disk II (sector images, .nib, WOZ), 3.5" (//c+
  drives, SmartPort and Liron units, firmware-eject payloads) and block
  devices (HDV card, CFFA, DAN ][, SmartPort and Liron hard disks). Before,
  the guest's writes went with one line in the log. A crash or a kill is not
  covered, and the ProDOS host folder has its own conflict copies. Pinned by
  `media_rescue`, also in the Windows portable set.
- A Step Back or Run Back whose replay leaves the original path no longer
  writes a hard disk, CFFA, SmartPort, Liron, DAN ][ or host-folder volume, a
  3.5" disk or a WOZ: the write is counted and withheld, and the replay given
  up. Before, the abandon left the blocks in the image and the autosave saved
  them to the file. Pinned by `card_snapshot_contract`.
- A Step Back or Run Back into a Disk II write the program had already
  completed no longer puts that sector back to its old contents when the disk
  is then saved or ejected (the motor coasting with the write still on, or a
  track the head had left): where the write stopped was forgotten at the
  restore. Pinned by `two_phase_mount` (case 15). A test now shows that a
  version-1 `PREWRITE` section still loads.
- A 3.5-inch write restored in the middle (a session or a save state)
  continues at the restored disk's angle, not at the one the running drive
  last used, which could put the rest of a sector elsewhere on the track and
  lose that block. Pinned by `smartport_35_smoke`.
- A //c Plus 3.5-inch disk ejected by its firmware while POM2 was closing
  could lose the blocks written during the eject's save; they are now written
  before the machine goes.
- A disk archive downloaded from a URL that cannot be opened (a cut-off zip,
  an error message sent instead of the file) is no longer kept in the media
  cache: the next try downloads it again. A file opened from your own disk is
  never removed. Pinned by `media_source`.
- On the Uthernet II in raw mode (IP65, Contiki), each frame received is a
  point no Step Back or Run Back crosses: Run Back used to land before a frame
  the card had already taken from the network, and the frame was lost.

### Windows and the interface

- A disk in a bay past the Apple II 3.5 Disk Controller Card's two units can
  be taken out from the SmartPort panel ("Empty bay N") — the entry below
  said it could be moved, and no path allowed it — and the units combo can set
  a session's eight-unit card back to two.
- Disk Inspector: with the window open and the machine paused, its clock kept
  one entry per screen frame without limit (about 3.5 MB an hour); a hard
  disk's block map is released at an eject and while the window is collapsed
  or behind another tab (a map left on an ejected bay went on recording the
  next disk with the window closed); "Drive in use" no longer freezes after
  about twelve days of emulated time. Pinned by `disk_head_trail`.
- Text Editor: in 80 columns, loading a pair picked on another page reads the
  two halves the user picked, not the current page's names. Clicking the page
  already on screen no longer ends an input recording. A page file of the
  wrong length is reported with its real size.
- Paint editor on a PAL //e: the DHGR fringing overlay no longer outlines
  every coloured pixel, and the swatches, the active colour and the paste
  preview show the colours the canvas is painted with.
- On a //c, a Step Back given up from a frame boundary no longer drops mouse
  motion made while the machine was stopped.
- SDK: the OpenEmulator mode's PAL delay line is decided at each
  `renderFrame` from the machine, so a host that picks its display mode before
  loading the ROM gets the same picture as one that picks it after.
- Windows: the libretro core no longer closes RetroArch on a `.m3u` line
  whose ANSI bytes read like an unpaired surrogate (the ANSI playlist case now
  has a test), and the Disk Inspector, the MIDI recording, the drive menu and
  the session files no longer throw on a file name holding one. The UTF-8
  path guard also catches `::fopen(` and `fopen (`.

### Not closed

- Where a Disk II write's end is not known (a restore forward in time, a
  version-1 `PREWRITE` record, a RESET within 100 µs of a sector's end on the
  bit-level sequencer), a completed sector whose last bytes did not change can
  still be taken back.
- A Super Serial Card receive interrupt can be lost when a byte arrives
  during the millisecond of a restore.
- A slot SmartPort card, or a Liron with its bus responder off, does not keep
  a DiskCopy image's "formatted by an Apple II" byte in a session (the
  interleave changes, no data).
- A Linux home under `/net/…` and a Windows profile redirected to a share are
  refused by the network-path fence for a session's recorded paths (the
  embedded copy is used); drops, pickers and the command line are not fenced.
- An 80-column text page is saved as two files, not atomically as a pair.
- Two POM2 processes can mount one image writable with no warning (the second
  writer's disk goes to a `.guest-…` copy; nothing is lost).

## 2026-12-02 — A fifth round of adversarial hunts, the Disk Inspector made to work, and Apple's drive chains

Ten read-only hunts over the entry below, then their fixes; the Disk Inspector
tried in the real app and repaired; and a check of POM2 against Apple's own
documents on which drive goes where.

### Sessions written by this build load in 1.3.0 again

Sessions, snapshots and input recordings written by the build of 2026-12-02
could not be opened by POM2 1.3.0 or older: the Sony drive record had moved to
version 2, and that record is in every machine's snapshot. It is version 1
again, and the disk's angle is an optional tail that older builds ignore,
written only while a disk is in the drive and turning. Proven by building 1.3.0's core from its
tag and loading states written by the fixed and the unfixed code. The one
exception is a Liron session saved with its bus responder off while one of
the card's own Sony mechanisms holds a disk and turns. With the responder on
(the default) the card writes its mechanisms' records without the angle (see
the entry above). A
DiskCopy image's "formatted by an Apple II" byte now survives a session and an
SDK state, in an optional core section (`D35FMT`). A write in progress keeps
the angle it was aimed with when the motor stops or the head crosses a speed
zone. In the libretro core and on the desktop, a DiskCopy disk saved by an
earlier version under `NAME.po` remains the disk that is mounted, played in
place or from the save folder, long names included.

### The Disk Inspector shows what it promised

The head trail, the derived head of a SmartPort 3.5-inch unit and the
hard-disk block map were all invisible in the real app because of the disk
turbo. While a drive streams, POM2 runs about fifty frames of machine time for
each frame on screen, so a mark that faded over three seconds of machine time
was gone in a twentieth of a second, before the turbo even stopped. Marks now
fade over about three seconds as the user sees them, with turbo frames counted
at the machine's normal rate; they still stand still while the machine is
paused. The block map no longer looks like a black rectangle: unread blocks
are drawn as a visible grid, blocks used earlier keep a faint tint, single
blocks are enlarged and the last one is ringed. A 3.5-inch disk shows both
sides side by side, with both heads on the same track and the one in use
highlighted. A new first entry in the drive list, "Drive in use" (the
default), makes the window follow whichever drive or volume is being read or
written, for example from the boot floppy to the hard disk, without flipping
back and forth when two drives are used in turn. The nominal 3.5" layout
follows Apple's formats (4:1 for an Apple II 800K disk, 2:1 for a Macintosh
one, ECMA-125's byte counts for 1.44 MB). The tests no longer leave their
temporary images behind (220 files of 32 MB had filled a disk). Pinned by
`disk_inspector_devices` and `disk_head_trail`; probe
`disk_inspector_ui_probe`.

### Drive chains as Apple documents them

Checked against the UniDisk 3.5 Owner's Manual (1984), the Apple 3.5 Drive
Owner's Guide (1986), the Apple II 3.5 Disk Controller Card Owner's Guide
(1991), Technical Notes UniDisk 3.5 #2-#4, TIL 03435 and the cards' ROMs.

- A Liron bay with no disk is no longer a drive on the SmartPort chain. The
  guest numbers only the bays holding a disk, in bay order, at its INIT scan,
  as the SmartPort card already did for a bay with no drive. A Liron with one disk in bay 5 presents
  one unit that ProDOS lists as S5,D1 and boots from, instead of fourteen
  units of which thirteen were offline. Numbers hold until the next power
  cycle (see the entry above for Ctrl-Reset). The session format is unchanged: sessions from 1.3.0 restore their
  fourteen numbers and today's sessions load in 1.3.0.
- The Apple II 3.5 Disk Controller Card (`superdrive`) takes two drives, like
  the real card. A configuration saved with more units comes back with two; a
  disk in a bay past them stays mounted with its settings and is listed as
  "Not reachable on this card" so it can be moved. A saved session keeps the
  count it was saved with.
- The slot cards carry Apple's names: the Liron is the "UniDisk 3.5 interface
  card", the `superdrive` card the "Apple II 3.5 Disk Controller Card
  (SuperDrive, 1.44 MB)". The catalog keys are unchanged. The Liron's
  documentation is corrected: its firmware speaks only the SmartPort bus (a
  read of the 4 KB dump finds no Sony address-field reader), so a real Liron
  cannot run a plain Apple 3.5 Drive; the same read finds only NMOS 6502 code,
  which is why the card is offered on a ][ and a ][+.
- Slot Config's "Disk port" row lists the drives in Apple's order on the //c
  and //c Plus (3.5-inch first, the 5.25-inch last). On a //c running the
  16 KB ROM 255, the SmartPort panel says that a real ROM 255 //c cannot reach
  a UniDisk 3.5 and that POM2 serves its own boot page.
- The 3.5" format byte and interleave are backed by evidence: $02 at 2:1 on a
  Mac 400K disk, $22 at 2:1 on a Mac 800K disk, $24 at 4:1 on a IIgs 800K
  disk (Apple's 1984 drive specification 699-0285-A and decoded flux
  captures); 1:1 on PC and Mac 1.44 MB disks (flux captures, MS-DOS 4.0's
  FORMAT source); 2:1 for the SuperDrive card's ProDOS default.

### Disk II

A session or save state taken while a program writes past track 34 of a
sector image (a 40-track DOS, a copier) now loads; such a state used to be
refused, under libretro run-ahead on every frame. Which sector a cut write
leaves unfinished is decided by where the write stopped, not by whether the
torn sector happens to decode: a torn data field passes its checksum about
one time in 64, and such a field was saved half new, half old. A write that
laid address fields as well (a format, a nibble copier) takes its whole track
back as the write found it. When the save a session load makes first finds
that another program changed the disk's file, the guest's disk goes to a
`.guest-…` copy and the drive is told. The `PREWRITE` section is version 2
and carries where each write stopped; version 1 still loads. Pinned by
`two_phase_mount` (cases 13 and 14) and `session_writable_media`.

### Step Back and the host

After a Step Back or Run Back lands, every mouse again follows the host
pointer and button: a release made while the machine was stopped no longer
leaves the button held and a drag going. A Step Back given up from a frame
boundary no longer reverts a key or pointer movement given while the machine
was stopped. Replays no longer touch the host: the Uthernet cards neither
poll nor receive, and serial, MIDI, FujiNet and printer output is withheld,
so a network reply that arrived while the machine was stopped is no longer
swallowed by the replay and lost. A speech chip whose rate was changed twice
within one phoneme no longer makes an exact Step Back be refused, and on the
AppleWin mouse a step forward from a landing followed by another Step Back is
no longer refused. Pinned by `card_snapshot_contract`.

### Editors

- A focused editor owns its own keys: Ctrl+C, Ctrl+V and the tool letters no
  longer also reach the running program (Ctrl+C broke a running BASIC program,
  Ctrl+V pasted the host clipboard into it). The status line says where the
  keys go; click the Apple II screen to type to it.
- The undo history is cleared when the machine is reset, a session is loaded
  or time is rewound, so an undo can no longer write old bytes into a new
  machine.
- An 80-column page is saved as two BLOAD-able 1 KB files, `NAME#060400` and
  `NAME.AUX#060400`; the earlier single 2 KB file still loads.
- "Keep this page on screen" has one owner (arming one editor's releases the
  other's), refuses a double mode on a ][ / ][+ instead of looping, and no
  longer blames "the program" after a reset. An action that changes nothing
  no longer ends an input recording.
- Zooming a scrolled canvas with the wheel or a pinch no longer jumps.
- On a PAL //e both editors and the Page Inspector show the PAL encoder's
  colours, like the screen.
- The picture converter's "Flashing" option is gone: a flashing character only
  ever repeats an inverse or normal shape. Apply is disabled when the chosen
  character set cannot be read, and the running machine's set follows a
  dual-bank ROM's active bank.

### Smaller things

- On a PAL //e, graphics below a TEXT period came out over-saturated (the
  monitor model's gain fell as slowly as it rose); it now drops at once.
- On Windows, the Debugger no longer closes POM2 when a cc65 debug file, an
  ACME report or a source map names a file in the system's ANSI code page
  ("Démo.s"); a libretro `.m3u` saved in ANSI loads instead of crashing
  RetroArch. The path helpers in `Utf8Path.h` no longer throw on any text.
- On Linux the /net fence also refuses lookups in an automounter program map
  named without a path, in a map this process cannot read, and in the FUSE
  automounters smbnetfs and afuse. A symbolic link whose file system reports
  an enormous size no longer makes the path check allocate that much memory.
- A mounted image's lock file is kept alive for sessions that last for days
  (macOS's daily `tmp_cleaner` deletes anything in /tmp untouched for three
  days, even if open or locked), and a Liron bay and a SmartPort unit take a
  3.5" disk through the two-phase mount, the image read before the machine
  lock.
- Two compile errors of the previous push are fixed: a captureless lambda
  using a local constant (MSVC) and a shadowed loop variable in a test (GCC).

### Not closed

- The absolute saturation of the PAL //e picture is probably too high, which
  makes the strongest colours clip; nothing measured settles the level yet.
- The Disk Inspector draws no angle for a real Sony head, only its track.
- A //c and a //c Plus accept more drives than Apple supports (two UniDisk 3.5
  on a //c; three external drives on a //c Plus): stated in the tooltips, not
  enforced.
- A replay that diverges can still write a block device's in-memory image
  before it is abandoned. (Closed in the entry above.)

## 2026-12-02 — A Text Editor, the Disk Inspector's head trail, the PAL encoder, and the second open list

### Text Editor (Tools ▸ Creative tools)

A Text Editor joins the Paint Editor under Tools. It edits either TEXT page, in 40 columns or 80 on a machine
with an aux bank, live in the Apple II's memory with undo and redo. Click a
cell and type: the keys go to the page until Esc gives them back to the
Apple II, and arrows, Return and Backspace work as on a screen. Clicking a
cell captures the keyboard from that very frame, so no first keystroke slips
through to the Apple II. Typed characters can be normal, inverse or flashing,
or MouseText under ALTCHARSET, which a toggle in the editor shows and sets.
Flashing characters blink in step with the emulated screen, on the canvas and
in a character grid drawn with the machine's own glyphs (the screen and the
editor now share one rule, `Apple2Display::textFlashPhase`; the Page
Inspector's TEXT panes blink with it too). That grid feeds a Pencil, beside
Fill, Eyedropper, block copy/paste and Clear. Pages load and save as
NAME#06AAAA binaries, and screen holes are never written.

A picture can be turned into text with the converter from POM1
(`textpaint/TextArt.*`; its 40 × 24 grid follows RDK Apple-1's Photo → ASCII),
which matches each cell's shape or brightness against the real glyphs,
inverse ones included. You choose the character generator to match against,
among the catalogued dumps present in `roms/`, and only the codes that
machine can show are used (no lower case on a ][+; MouseText only on
request; flashing codes never, since a flashing character adds no shape). The preview shows the page as that machine would
draw it. Apply can also switch the machine's ALTCHARSET to match, in the same
undo step; what it cannot change is the character generator itself, and the
dialog says so. Pinned by `text_art`; module `src/textpaint/`, keys
`text_editor_*`.

### Paint Editor

- **Fit really fits.** The button picked the largest whole rung of the zoom
  ladder that fitted, which could leave close to half the window empty and
  read as "Fit did nothing". Fit is now a mode: the page fills the window at
  whatever scale that takes and follows it; any zoom step leaves it for the
  ladder (`hgr_paint_fit`, on by default).
- **Removed from the View menu:** the 4:3 display, the flipbook, the ghost of
  the other page and the onion skin (with its button in the import dialog).
- **Coordinates are those of the mode's own points**: 40 × 48 blocks
  in GR, 80 × 48 in DGR; they showed the 280 × 192 position.
- **Picking a page 2 really shows it when 80STORE is on**: 80STORE is
  switched off for that pick, and the status line says so. When the running
  program later takes the picked page off the screen — 80STORE back on, the
  other page, another mode — both editors say so plainly and offer to show it
  again, without ever fighting the program. Both editors also offer an
  opt-in "Keep this page on screen", off at every launch: while it is
  ticked, POM2 puts the picked page back whenever the program takes it off
  the screen (never otherwise), pauses during an input recording or playback
  or while the machine is stopped, and lets go at a reset, a profile switch,
  a session load or any rewind. Pinned by `page_monitor_policy`.

### Disk Inspector: where the head has been, 3.5" disks, hard disks

The Disk Inspector now shows where the head has been. With **Head trail**
ticked (the default), every track the head passes over leaves a ring that
fades over about three seconds: one colour where it read, another where it
wrote, the Memory Heatmap's two. The drive records the trail itself when the
head steps, the motor stops or a write starts, so a seek that goes out and
back inside a single frame under disk turbo still shows. The fade runs on the
emulated machine's clock, so it stands still while the machine is paused and
follows any speed setting. The trail is never state: no snapshot, session,
rewind frame or replay check holds it.

The window now also shows 3.5-inch disks (both sides side by side since the
entry above). A WOZ or MOOF
image is drawn from its capture. A `.po` or `.2mg` is drawn as the nominal
layout of its sectors, and the window says so. For SmartPort units, which
serve blocks with no modelled head, the head is placed on the last block
served and labelled as derived from block access. Hard-disk volumes (HDV,
CFFA, SmartPort or Liron hard disks) get a block map instead of a made-up
platter: every block in order, lit as it is read or written; a volume's
blocks are only tracked while the window shows it. Pinned by
`disk_head_trail`.

### A 3.5" Apple II disk is laid out as Apple's formatters lay it

The Sony 3.5" drive used to lay every block image out as a Macintosh disk
(MAME's 2:1 sector order, format byte $22). It now lays out an Apple II disk
the way Apple's own formatters do: 4:1 with $24 ([B] Apple II Tech Note
UniDisk 3.5 #4, "The Macintosh uses a 2:1 physical block interleave; the
UniDisk 3.5 uses a 4:1 interleave"; [C] the UniDisk 3.5 and //c Plus ROMs).
An HFS or MFS volume keeps 2:1 / $22. The drive and the Disk Inspector take
the order from one function, `sony35::formatFor`; the write-back, which finds
sectors by their address field, is unchanged. The block-to-track order
(cylinder order) was confirmed against the same ROMs. A DiskCopy 4.2 image
formatted by an Apple II (format byte $24) now converts to a POM2 `.2mg`
that keeps that byte in a creator chunk, so a IIgs-formatted HFS disk is
laid out 4:1 like the original; other DiskCopy images still convert to
`.po`, and copies already converted keep the guest's writes. A 400K disk
stays 2:1 / $02: the only single-sided format Apple II hardware offers is
that one ([C] 3.5 Disk Controller card ROM). The format byte and the
interleave are backed by captures: Apple's 1984 drive specification
(699-0285-A, Appendix B) and decoded flux captures show $02 at 2:1 on a Mac
400K disk, $22 at 2:1 on a Mac 800K disk and $24 at 4:1 on a IIgs 800K
disk; captures of two Mac HFS disks and one PC FAT 1.44 MB disk, with
MS-DOS 4.0's FORMAT source, confirm 1:1 there (hashes in DEV § SmartPort
3.5" stack). The Inspector's nominal 1.44 MB track uses
ECMA-125's byte counts — a 146-byte index gap, 675 bytes a sector, a 204-byte
track gap — replacing a 658-byte guess, at Apple's documented ProDOS default
of 2:1 ([B] Apple II 3.5 Disk Controller Card Owner's Guide, 1991, p. 37)
and 1:1 for a FAT or Macintosh volume. A recording of host input
(`.pom2rec`) made before this change that reads a synthesised 3.5" track no
longer replays: playback stops at the first fingerprint that differs.

**The disk keeps turning.** A 3.5" disk on the //c Plus or a Liron now keeps
turning while the firmware looks at another drive. The IWM restarted the
revolution at every drive select, and the //c Plus deselects after every
block, so every read began at the index and the sector order made no
difference. The angle now belongs to the drive: taken at motor spin-up, kept
across a deselect and a head step, continuous across a speed zone, and saved
in the drive's snapshot (since the entry above: an optional tail of the
version-1 record, which 1.3.0 reads and ignores). Measured
on the //c Plus internal drive, 1600 blocks of an 800K ProDOS disk now read
in 97.6 s instead of 173.7 s, the ProDOS banner of A2DeskTop comes at 3.8 s
instead of 5.8 s, and a Macintosh-layout 2:1 disk takes the 248 s the real
firmware needs for it ([C] //c Plus ROM bank 1 `$EB97`: it denibblises a
sector after it has passed, about 22 000 cycles — longer than a 2:1 track
leaves, shorter than a 4:1 one, which is why Apple formats 4:1). Pinned by
`iicplus_boot35` (rotation check) and `smartport_35_smoke`.

### PAL machines get their colours from a model of the //e's PAL encoder

PAL //e profiles now get their colours from a model of the //e's PAL encoder
(`PalColourEncoder.h`) instead of an NTSC-style demodulation of the dot
stream. The circuit is Sather's Fig. 8.6 (the LS175 colour-word latch, its
summing resistors and the TCA650 used as a modulator) read with the TCA650
data sheet's pin functions: the net Apple's drawing calls "B-Y" modulates the
phase-alternated carrier, so it is V (Apple's own "V BAL" label agrees). The
four HGR colours therefore lie on two unequal, skewed axes. Green and violet
carry about half the chroma of orange and blue, and the hues are not 90°
apart. Against [A] photographs of a real PAL //e on a JVC TM-1010PN
(2026-12-02), the four hues fall within about 10° of the model (10.4° rms
over twelve bars; the encoder's V/U gain is the data sheet's typical value,
and the latch alignment is the one the photographs admit). Applied in the OE
composite pipelines and the LUT pipelines (HGR, DHGR, GR, DLGR); the OE CPU
demodulator is checked against a C++ copy of the shader to within one
level, the GLSL itself being run by no test. The AppleWin pipeline keeps
its own NTSC look. NTSC output is unchanged. The encoder is given to the PAL
//e only. A //c PAL — owners report it monochrome on a PAL-only monitor, its
signal carrying an NTSC-style 3.56 MHz burst ([E] owners' reports: lukazi,
"IIc PAL colour", 2015) — and a ][ / ][+ on 50 Hz timing ([B] Sather,
*Understanding the Apple II*, p. 1-5: "a 'Eurocolor' card in slot seven is
necessary for European color compatibility") decode their own NTSC-style
signal with PAL line timing; whether they should show a PAL-only monitor's
monochrome instead is open. The SDK no longer turns the PAL delay line on
for machines that send no PAL signal. The //c PAL's default RGB picture is
unchanged. Pinned by
`pal_colour_encoder`; the PAL golden hashes and corpus frames were recorded
again after looking at the pictures.

### The second open list

**Disk II, a write in progress.** A Disk II save state or session taken while
a program is writing a sector now carries a copy of the tracks that write
reached, as the write found them. It is an optional `PREWRITE` section, a few
hundred bytes, written only during a write, and an older POM2 skips it. A
disk restored there, by the libretro core, the SDK or a session, keeps that
sector as it was before the write when it is saved or ejected; until now the
save was refused and a `.recovered.woz` was left beside the disk. The
libretro core's run-ahead and rewind used to drop the copy on every frame and
now keep it. When a program selects the other drive with the write still on,
that drive gets its own copy. Loading a session over a drive being written is
no longer refused because its disk has unsaved changes: the load first saves
that disk as the load will leave it, every finished sector plus the
unfinished one as it was, writing the file with no lock held. Then it ends
the write and replaces the machine. A save that fails refuses the load with
the reason and leaves the machine as it was. Pinned by `two_phase_mount`
(case 9), `session_machine`, `session_writable_media` and `pom2_core_hdd`.

A write cut while its disk stays in the drive now ends the same way a write
cut by a disk change does. That covers the program selecting the other drive
with the write still on, and the spindle stopping under an open write: when
the motor's one-second coast runs out, or at a RESET. On a sector image the
sector being written gets back what it held before the write, at that
moment. Every sector the write had completed stays written, and the disk
saves instead of being refused with a `.recovered.woz` beside it. Disk
changes, saves during a write and session loads now restore sector by sector
too, not track by track. The sector being written starts after the last
address field the head passed, which DOS never rewrites; when that does not
decode, the whole track goes back as before. A sector the program tore
itself (by ending its own write in the middle of a sector), or wrote whole
but wrong, is still refused and saved beside the disk as `.recovered.woz`.
WOZ and nibble images keep the surface as it is. Pinned by `two_phase_mount`
(cases 10 to 12).

**The image lock, off the machine lock.** A mounted image's claim on its file
is now taken and released outside `stateMutex`. The claim is taken in the
unlocked read that already starts every two-phase mount, and the locked half
only moves it into the drive. A claim dropped while the lock is held (an
eject, a guest's own 3.5" eject on the CPU thread, a card torn down) waits in
a small per-thread list, carried by every `StateAccess`, and is released as
soon as the lock is let go. The remaining exceptions are claims taken next to
a whole-file read the lock already does: re-inserting an image into its own
drive, the inline fallbacks, and the profile switch's remount. Pinned by
`media_file_lock`, `two_phase_block_mount` and `smartport_card_smoke`.

**The replay check reads the cards' registers.** Step Back and Run Back now
check more of the machine before they land: the Mockingboard's and the
Phasor's 6522 timers and AY registers, the speech chips' timers, the two
Uthernets' registers and transmit buffer, the mouse cards' microcontroller or
protocol state, the Super Serial Card's settings, and the latches that decide
what the VidHD and Le Chat Mauve show. Anything the host feeds these cards
(network data, the pointer, synthesised audio) is left out, so an exact
replay is never refused for it. Each rewind frame now also remembers the host
pointer the mice were reading: a pointer moved over the screen while the
machine is stopped no longer sends the replay down another path. Pinned by
`card_snapshot_contract`.

**The /net fence against the real thing.** The Linux CI job installs the
automounter and mounts two maps that answer any name, the built-in `-hosts`
map and a small program map, at folders not called `net`; `session_machine`
shows that a recorded path below either map is refused before the automounter
is asked anything. The Windows job maps a drive letter to a share of its own:
a file on the letter is accepted, the same file spelt as the share, or
reached through a link that names the share, is refused. Each job requires
its cases to run, so they cannot quietly disappear.

### Smaller things

- Help ▸ Thank you: a name is spelled right, and the line under French
  Touch's logo no longer says it comes from DIX.

### Not closed

- The PAL encoder's V/U gain is the TCA650 data sheet's typical value, not a
  measurement of the board (the photographs do not prefer another), and
  which of the four dot alignments its latch takes rests on the photographs:
  Sather's text reads the other way. The //c PAL's board and Apple's PAL
  modulator for it were not found; what its composite modes should show is
  an open choice.
- A block image does not record a UniDisk disk formatted single-sided by a
  SetSides call (4:1 / $04), nor a ProDOS 800K the 3.5 card formatted 2:1;
  both are laid out by the default rule.

## 2026-12-02 — The open list of the fourth round, closed

Five pieces of work on the items the entry below listed as not closed.

### A 5.25" sector image leaves a drive in the middle of any write

A 5.25" sector image (.dsk, .do, .po) can now be ejected or saved in the
middle of a write in the last two cases that still refused it. After a Step
Back or Run Back that lands inside a write — even one the program has
finished since — the disk taken out keeps every sector the program finished
and the unfinished one as it was before the write. The same applies when the
program moves the head while still writing: every track that write reached
goes back to how it was, instead of the save being refused with a
`.recovered.woz` beside the disk. The card keeps one copy per track the write
reached; across a rewind it keeps them only when the restored track differs
from the copy along one stretch no longer than the write could have covered
(`onlyTheWrittenArcDiffers`; its 64-cycle margin is grade F).

Loading another session while a drive is being written is no longer refused:
the write ends with the load, as it does when a disk is changed. The load is
still refused, with the reason, only when that disk has changes not yet
saved, since a disk being written is saved once the write ends. Pinned by
`two_phase_mount` (cases 7 and 8) and `session_machine`.

### Two POM2 windows see each other's drives

Two POM2 windows sharing one user data folder now see each other's drives.
Each mounted disk image holds a lock that another POM2 on the same computer
can test (`MediaFileLock.h`), so opening an archive in one window no longer
renames a cached disk that sits in a drive of the other. Before, the drive
went on saving under the old name while the cache served the renamed copy,
and its saves were lost to every later open. The lock lives in a small file
in the user's temporary folder, never beside the image. The system releases
it when POM2 quits or crashes, so nothing is left to clean up. If the lock
cannot be taken, POM2 behaves as before. It never refuses or delays a mount
or a save. Pinned by `media_file_lock`, which holds the lock from a second
process and kills it.

### The /net fence on Linux and Windows

On Linux the /net fence now decides by the mount a lookup would be made in,
not by the folder's name. The walk matches each folder to its mount in
`/proc/self/mountinfo` and stops before any lookup in an automounter mount
that answers any host name: the `-hosts` map, or a program map such as
`auto.net` or `auto.smb`. That holds wherever the mount sits, at /net, at
/nfs, or bound under another name. Maps of home folders, direct triggers and
the mounts below a host already chosen still pass. A /proc link that names
its target by an absolute path (`/proc/<pid>/root`, `cwd`, `fd/<n>`) is no
longer followed, because the system follows the object it names, perhaps in
another mount namespace, not its text. A recorded path through one is
reported missing.

On Windows, a working directory given as `\\?\C:\…` counts as the same
folder as `C:\…`. Share paths that differ only in letter case or slash
direction count as one folder. The share and junction checks, including a
volume's own `\\?\Volume{…}` name, now run in the Windows CI job instead of
never having run. Pinned by `session_machine`.

### The replay witness reads the video cards' own memory

Step Back and Run Back now also refuse a replay that stored different bytes
in a video card's own memory: the Videx Videoterm's and UltraTerm's VRAM
(which the 6502 writes through the `$CC00` window and reads back a quarter
at a time) and the E-Z Color's 16 KB behind the TMS9918A's data port. Each
card adds its registers and a digest of its VRAM to the check, the same way
the Saturn and the Slinky do. The E-Z Color leaves out the renderer's
scan-line cursor: the guest never sees it, and a restore resets it from the
beam, so comparing it would have refused exact replays that stop in the
lower border. Nothing saved changes: the check exists only in memory. Pinned
by `card_snapshot_contract`.

### A callgrind export names a routine by its cell

The debugger's callgrind export now names a routine by the memory cell an
instruction really runs from, the same way the Debugger's own label lookup
does. With a Premium SoftCard //e inverting A15, the profiler records an aux
fetch at `$0123` as `aux0a15`, but that instruction lives in aux memory at
`$8123`. Until now the export looked for a label only under the `aux0a15`
spelling, so a symbol file that named the routine by its real location
(`aux0:$8100`) was ignored and the time was filed under "page $01". The
export now looks up the nearest label by the physical cell, in that cell's
bank, alongside the nearest bank-free label at the fetched address, and the
nearer one wins. Profiles taken without the flip come out exactly as before.
Pinned by `instruction_trace`.

### The interface zoom slider applies when it is let go

View ▸ Interface ▸ Zoom applied the new scale at every step of the drag.
Applying it resizes the menu and the slider with it, so the grab slid out
from under the pointer and the value ran away. The slider now shows the
value while it is held and applies it on release. Zoom in, Zoom out and
Reset are clicks and stay immediate.

### Not closed

Taken up in the entry above.

## 2026-12-02 — The fourth round's list

What the fourth round of hunts found in the third round's fixes, closed.
Two of them replace a patch by a model, because each patch had opened new
cases at its edges.

### A 5.25" disk can be changed at any moment again

The third round refused a disk change while the program was writing a
sector, one route at a time; the fourth found five routes where the refusal
itself did harm (a `--mount` after a held session load always refused, the
libretro core left with an empty drive, "Insert disk and boot" refused
although it cold-boots next). The refusals are gone. The write now ENDS with
the change, as it would have long before a hand could swap a real floppy,
and the new disk never receives the rest of that sector.

- The disk taken out keeps what was written, as a diskette pulled mid-write
  would. A WOZ or `.nib` keeps the part-written sector. A `.dsk`, `.do` or
  `.po`, which cannot store a damaged sector, keeps that track as it was when
  the write began, and every other change the program made — so ejecting,
  swapping or quitting during a write no longer refuses to save the disk or
  leaves a `.recovered.woz` beside it.
- A save made while a write is going on (quit, profile switch, the libretro
  core's flush) stores a sector image with that sector as it was before the
  write; the core's periodic save waits for the write to end (new SDK call
  `diskBeingWritten`).
- The Floppy Emu's status line gives the reason when it cannot mount.

### The /net fence decides from what the system resolves

Patched three times, one spelling at a time. The POSIX check now walks the
path the way the kernel resolves it, folder by folder, and on a Mac stops
before any lookup in an automounter map that takes any host name — however
the path was spelt: `/.nofollow/`, `/.resolve/<n>/`, a "System" written with
a long s. The text test remains as the cheap first screen. Grades are in the
code; the spellings of the automounter's own mount names are [F] until
someone turns `/net` on and prints them.

- A recorded file in a folder that no longer exists is reported missing,
  never called a network path. The control server answers 403 for a path it
  cannot walk folder by folder, a save into a missing folder included.
- Windows: the Debugger shows source files beside a map loaded through a
  link to the user's own share again; the share check reads a path the way
  Windows trims it, also after a volume mounted in a folder. Not run here.
- `/session/load` and `/program/load` screen a recorded path's text before
  the fence walks its links: a refused outside path gets the same words
  wherever its links lead.

### Media

- Ticking "Write-protected" on a diverted drive while the program is still
  writing no longer moves the disk to a second, writable copy. Ticked right
  after a save on an image another program changed, it protects the copy the
  save went to; while the drive is still writing, the tick is refused with a
  message and works once the drive is quiet.
- A diversion during a kiosk session entered from the desktop reaches the
  settings as soon as they can be written again.
- A ShrinkIt, DiskCopy or A2R disk inside an archive keeps the guest's saves
  when its cached copy is renamed: the disk converted from it moves with it,
  and nothing moves while that disk is in a drive.
- A cache written by a development build of 2026-12-01 or 12-02 keeps its
  saves where two names now fold together or a name was over 160 bytes; the
  cache marker records which naming it follows.
- A disk cached before 2026-11-07 and still in use offers the archive's other
  disks in the drive's menu again.
- 7z: one damaged disk in a solid block no longer loses the block's other
  disks, and a block that fails to decode is refused once instead of being
  decoded and counted again per disk. The libretro core no longer holds the
  disks to come beside the block they came from. Two disks of a set that
  share a name can no longer swap while older cache names are kept.
- A `.mid` recording whose save fails is kept, still recording, and the
  message asks for another place; the file saved at quit is claimed by the
  write itself and can no longer replace another one.

### Debugger

- Under the A15 flip, Run To Cursor stops on the cell the clicked line
  reaches (it ran on forever, waiting for the address as written); a
  breakpoint or Watch row puts the listing where the CPU reaches that cell;
  Go to refuses an `aux0a15` address no access can have.
- Symbol labels and source-map rows are found by the cell they name. A map
  row written `aux0a15:` is cut where the cells it reaches stop following
  each other, and a map that gives the same cells two source lines under two
  spellings is refused as overlapping.
- Memory heatmap: a Step Back of one instruction restarts the map under an
  accelerator too ("back" is judged on the 6502's cycle counter, not the
  beam's clock), and a load to a LATER point of a run clears the map, the
  interrupt load and the monitoring bars as a load to an earlier one did.
- Step Back and Run Back refuse a replay that stored different bytes in a
  RamWorks bank other than the selected one, in a Saturn's banks or in a
  Slinky — compared as a digest, about 0.5 ms per check on an 8 MB RamWorks.
- The SoftCard II's OS-call trace prints nothing after a restore or a
  misread byte until the stream fits a whole call again, instead of staying
  out of step for as long as a program polls the console.

### Tests

Two replay-pacing checks (ALS CP/M Card, Applicard) could not fail; the ACME
"deep" case claimed to measure a speed nothing measures and is now an
equivalence check at the full depth of 4096; the `.pom2rec` clock comment and
its fastest case described a machine that cannot exist; two resolver tests
depended on how fast the machine starts a thread.

### Not closed

Taken up in the entry above.

## 2026-12-02 — A third round of adversarial hunts, over the day's own fixes

Ten read-only hunts over the three commits of the day, then their fixes.

### Sessions and drives

- A 5.25" disk can no longer be swapped into a drive at the moment the program
  is writing a sector to it. The new file used to receive the second half of
  that sector while the first half stayed on the old disk: a `.dsk`/`.do`/`.po`
  then refused every later save of that track, and a WOZ kept the broken
  sector. The swap is refused, the drive keeps its disk, and the message says
  to let the program finish its write and mount again (a RESET ends a write
  that never finishes). Every route is covered: the drive rack, `--mount` and
  `--session-reopen-disks` after a `--session-load`, `/disk/mount`,
  `/program/load`'s `"mount"` and `"reopen_disks"`, the SDK and libretro
  insert. It matters most after loading a session saved during a disk write,
  where the machine is held still in the middle of the sector.
- When another program changed a //c+ 3.5" disk image and POM2 quit within a
  second of the guest's last write, the next launch mounted the other
  program's file and saved over it. It now mounts the copy that holds the
  guest's disk.
- Ticking "Write-protected" on a drive whose disk is being saved to a copy now
  protects that copy. It used to protect the other program's file, and the
  disk came back writable after an Apply, a machine switch or a relaunch.
- When a disk starts being saved to a copy, the settings name the copy at
  once (Disk II, 3.5" drives, hard disks; `StorageCoordinator_Diversions.cpp`).
  They used to name the other program's file until the next Apply or clean
  quit, so a crash in between relaunched on it.

### Archives and the media cache

- A disk an older POM2 cached under its old name is no longer renamed while it
  sits in a drive (the second rename of that function had no guard). The copy
  is served where it stands and moves once the drive lets go.
- `POM2 game.zip` on the command line and `pom2_headless --disk` no longer
  rename an older POM2's cache copies: they run before the remembered drives
  come back, so they cannot know whether a drive holds one.
- A `.7z` can no longer make POM2 or the libretro core decode without limit.
  The bound is in the shared reader: at most 256 MiB of solid blocks per
  archive, counting a block every time it is decoded again. A playlist going
  back and forth between two blocks used to decode gigabytes from one drop;
  the core, reading members by name, had no bound at all. The disks of a set
  are now read block by block, so a real archive decodes each block once.
- Two archive disks whose names differ only by an accented letter's case or
  by Unicode form ("Été.dsk" written two ways) get two cache files on macOS
  and Windows. The second disk used to be never unpacked, and a playlist
  offered a disk 2 that mounted disk 1.
- A `.gz`, a ShrinkIt or DiskCopy disk, or a URL whose name is over about 200
  bytes mounts under a shortened name instead of being refused.
- Limit, now written where the registry is declared: two POM2 windows sharing
  one user data folder do not see each other's drives.

### Paths and the control server

- On a Mac with the network automounter turned on, `/System/Volumes/Data/net/…`
  is refused like `/net/…` (grade F in the code: the mount point is inferred,
  with what would settle it).
- On Windows, a path that passes through a symbolic link or junction pointing
  to a network share is refused before anything connects to that share; links
  are read without being followed. Not run here: no Windows machine.
- A control-server path that is not valid UTF-8 gets a 403. On Windows the
  connection used to close with no reply.

### Network and MIDI

- The 60-second lifetime of a resolved name, added this morning, erased the
  address before its replacement existed: with a slow host resolver, one
  connection a minute could fail where it used to succeed. The last known
  address now serves while a fresh lookup runs, and a refresh that fails
  keeps it: the host's resolver says "no" for a network that is down as for
  a name that is gone, so a laptop waking must not lose the hosts the guest
  was talking to. Bounded: a held address is asked again every 30 s, and
  ten minutes past its lifetime it is dropped (`kMaxStale`).
- The built-in NAT takes a late DNS answer in when it arrives, with its real
  age, instead of serving it as new hours later; a NIC reset cuts off the
  lookups in flight, so an answer from before it cannot land after it.
- A `.mid` recording still running when POM2 quits is saved to the user data
  folder as `pom2-<date>-<time>.mid` instead of being lost.

### Time

- A damaged or hand-made `.pom2rec` whose clock entry claims a machine clock
  no Apple II can run at (1 Hz) is refused when it opens; it used to freeze
  the CPU thread for minutes through a Z80 card. The Z80 cards and the
  Workstation Card also ignore a clock outside 0.1 MHz to 1 GHz, as the Echo+
  and the Porte Parole already did.
- Step Back and Run Back refuse a replay that differs only in RAM the 6502 is
  not reading at that moment: the aux RAM a Premium SoftCard //e's Z80 runs
  in, aux bytes written under RAMWRT, a language-card bank written under the
  ROM. They are now tested with the Applicard, the SoftCard II, the Premium
  SoftCard //e and the SoftCard holding the bus.
- The SoftCard II's OS-call trace starts again with the restored machine
  after a rewind instead of printing garbled calls.

### Debugger

- A breakpoint or watchpoint typed as `aux0a15:$D123` — an address no
  A15-inverted access can reach — was stored as written, and every session
  saved with it was then refused at load (File ▸ Load session, the quick
  slots, the browser's automatic resume). Such an address is refused when
  typed, and a session already saved with one loads without that entry.
- "Conditions of the breakpoint…" opened from a listing line under the A15
  flip showed an empty editor, and Apply erased the stored condition and
  gate. Two "already armed?" checks and the Memory Map's zero shading had the
  same wrong key.
- Memory heatmap: a Step Back of one instruction restarts the map, as a
  longer one already did (the test was on a 256-cycle stamp), and the Premium
  SoftCard //e's Z80 shows on the AUX column as DMA.
- An ACME report that nests macros deeply and switches source files many
  times no longer walks every open input at each switch.

### Not closed

A fourth round of ten hunts read these fixes before they were committed and
found nothing severe. Two of its findings are fixed above (the failed DNS
refresh, and a resolver test that waited 5 ms for a thread to start); the
rest is the subject of the entry above this one.

## 2026-12-02 — A resolved DNS answer expires

`W5100NameResolver` kept a resolved address for the whole session, while the
virtual DNS (`NatDns` `kTtlSeconds`) tells the guest to ask again after 60 s:
the second query got the first answer, so a host whose address moved (CDN
rotation, a network change) stayed unreachable until a cold boot. A positive
answer now lives `kPositiveTtl` = 60 s, the lifetime the proxy announces; the
W5100's own virtual DNS shares the resolver and the lifetime. The built-in
NAT's NIC reset also clears its resolver's cache, as `W5100Device::reset`
already did for its own — a name cached before a power cycle answered after
it. The change sat on an unmerged branch since 2026-11-12. Pinned by
`w5100_name_resolver` and `builtin_nat`.

## 2026-12-02 — Ten adversarial hunts over the fixes of 2026-12-01

Each of the ten areas below was read again with one aim: prove the fix of
the day before wrong, incomplete, or harmful to the code beside it. What
held is not listed. Nothing here changes what a program sees at x1 with no
accelerator.

**Sessions and drives**

- A session saved while DOS or ProDOS was writing a sector loads on another
  machine (another profile or card set). The load refused half-way, leaving
  the running machine with the session's cards and its own memory. A drive
  being written to on the RUNNING machine is still refused, before anything
  is touched, and the message says that RESET ends a write the program never
  finishes.
- A floppy whose image another program changed comes back as the copy POM2
  was saving it to after a Slot Config Apply, a machine switch, a relaunch or
  a session reopen. It came back as the other program's file, and the guest's
  next saves went into it. Every drive: Disk II, //c+ 3.5", the 3.5" and
  hard-disk units of SmartPort and Liron cards, the DAN ][ (a bay tells its
  image from the file a remount opens: `MediaBayInfo::remountPath()`). A
  Slot Config Apply records the disks after its own save, so a disk first
  diverted by that save comes back as its copy too.
- Write-protecting a `.guest-…` copy or a `.recovered.woz` is respected: the
  disk carries on in a fresh copy and the protected file is not written again.
- HDV: a diverted copy that was deleted is made again, whole (every later
  save failed, and the writes were lost at quit). A late verdict from a save
  taken before the diversion no longer makes every autosave copy the whole
  volume under the machine lock. A SmartPort card's 3.5" unit reports a
  diversion made by a flush, as the Liron did.

**Archives**

- A ShrinkIt archive with two disks named alike (`ULTIMA.V.1`, `ULTIMA.V.2`)
  gives both; a member name that is not UTF-8 mounts (the bytes become `_`;
  on Windows it could end POM2); a name over 200 bytes mounts, cut to 160
  with its extension kept.
- A cache move that fails is reported and tried again at the next open,
  instead of being recorded as done. A crafted `.7z` cannot make POM2 decode
  gigabytes for a few kilobytes: the set stops at 256 MiB of solid blocks.
- The one-time move of an older shared cache copy no longer renames a file a
  drive is using (the drive then saved into a name the cache never served
  again). Every disk image claims the file it was read from, in the app, the
  libretro core and headless alike; while one of an archive's disks is in a
  drive the archive opens with its older cache names, and the move happens
  at the first open after the eject.

**Paths and the control server**

- A recorded path that reaches `/net/…` only through a symlink
  (`/var/run/../net/host/x`, `/proc/self/root/net/host/x`) is refused like a
  plain `/net` path. POM2 walks the links itself with calls that mount
  nothing; the control server's fence does the same, and the Debugger's
  Source tab no longer opens a source-map row placed on another machine.
- Windows: a file opened through the control server from a mapped drive
  keeps its drive-letter spelling (recorded as UNC, the next session load
  refused it).
- A token of only spaces no longer opens the server while the log and the
  panel say a secret is set; an environment variable of only whitespace
  counts as unset. `GET /slot-log` keeps a half-read log across a machine
  change. A `POST` whose body arrives in a second write with no
  `Content-Length` is a 400 (it ran the default hard reset).
- Uthernet II: the guest's own chip reset no longer re-arms the "said once"
  warnings, and each reason for a refusal has its line, so the one naming
  `uthernet_allow_loopback` is not hidden by an earlier refusal. FujiNet N::
  one line per device for a refused or unresolvable URL.

**Time**

- A speed budget within 1 % of x1 (an AI `/speed` of 17 100) no longer puts
  the cards' machine clock on the paced clock: timers and the platter ran up
  to 1 % off the beam, measurably, and it went into saved sessions.
- Slow motion with the disk turbo no longer freezes the machine with an Echo+
  or a Porte Parole plugged in: a full sound queue takes nothing more until
  it is played.
- Passport MIDI: a `.mid` recording survives a rebuild of the machine (every
  later note landed on one instant) and the host synth is silenced then;
  under MAX or the disk turbo the live port catches up instead of dropping
  note-offs; the pacing factor is read in one piece.
- A `.pom2rec` whose clock entry is zero, infinite or NaN is refused.

**Threads and gates**

- Using the cassette deck during an input recording ends the recording (it
  was saved as valid and never played back). `--step` during a rebuild is
  refused and logged. A run asked for as a rebuild began is no longer
  forgotten when the rebuild is refused. `/program/load` and `/session/load`
  replies say what happened when a switch overlaps them.

**Debugger**

- A crafted ACME report or cc65 `.dbg` (the symbol import this time) no
  longer hangs the UI.
- Premium SoftCard //e: with the A15 flip and ALTZP, the heatmap records
  `$D000-$FFFF` on the aux RAM the CPU reaches; a Memory Viewer on aux shows
  the text page at `$0400-$07FF`, not the card's DRAM.
- Premium SoftCard //e, A15 inverted: a bank-qualified breakpoint, BPMR or
  BPMW stops on the physical aux cell the 6502 reaches. `aux0:$4123` catches
  a flipped ALTZP write to `$D123` in bank 1 and `aux0lc1:$D123` no longer
  does; `aux0:$8123` catches a flipped access to `$0123`. The listing names
  such an access `aux0a15` (`aux0a15lc1` / `lc2`); a breakpoint typed that
  way is kept under the cell it reaches, so saved sessions hold only
  physical banks and an older POM2 reads them. The heatmap's magnified
  zero-page and stack grids follow the CPU to aux `$8000-$81FF`. Still
  named `aux0:$0400-$07FF`: the card's own DRAM under the text page.
- Step Back / Run Back while a card's own processor runs (Premium SoftCard,
  Applicard, SoftCard II, SoftCard, ALS CP/M Card, Workstation Card) land the
  card where it was. Restoring a rewind frame restarted the card's leftover
  timing at zero, so each replay ran its Z80 or 65C02 slightly ahead. A
  rewind frame records that timing beside the card (`PACEn`, never in a
  file), and under an accelerator every card's share of a bus tick. The
  replay check covers those processors: one that strays is refused and the
  machine put back.

## 2026-12-01 — Ten bug hunts: data safety, session paths, time, the new inspectors

Ten read-through hunts, one area each, then the fixes. Nothing here changes
what a program sees at x1 with no accelerator.

**Data that could be lost**

- `pom2_cpm` no longer takes a DOS 3.3 disk or an empty ProDOS volume for an
  empty CP/M disk. Their track 3 is still zeros, which read as a blank CP/M
  directory, and a `put` wrote a directory over the VTOC. An image holding a
  DOS 3.3 VTOC or a ProDOS volume header is refused; a CP/M-formatted disk
  (`$E5` directory) still opens empty.
- A `.zip` or `.7z` can no longer fill the disk. Every image member was
  unpacked into `media_cache` at mount, with a cap per member and none on the
  set, and the zip reader accepted several entries naming the same data (a
  3 294-byte zip wrote 40 MB). Entries that share or overlap their data are
  refused (in the shared reader, so the ROM import too), and the set written
  beside the mounted disk stops at 100 images or 128 MiB, with a note saying
  how many disks were left in the archive. The mounted disk itself always
  mounts, as before.
- Two disks with the same file name in different folders of one archive (or
  names differing only in case) shared ONE cache file, so the second was
  unreachable. Colliding members take their folder into the cache name
  (`side1_game.dsk`); the others keep theirs, and the old shared copy — the
  guest's writes in it — moves once to the member it was unpacked from (a
  `<key>.leaves` marker in the cache records that it was done).
- A mount's own side files are its own. The `.guest-…` copy of a diverted
  mount and the `.recovered.woz` of a refused save were rewritten on every
  commit or retry without looking at them, and could be mounted in a second
  drive meanwhile (the refusal message suggested it): a save made there was
  replaced by the first drive's next retry. They are now HELD by the mount
  that writes them (mounting one elsewhere is refused until that disk is
  ejected), checked like any image before a write (changed by another
  program → left alone, a fresh name), and a recovery copy whose content has
  not changed is not rewritten. Floppies and HDV.
- //c Plus: a guest eject strobed while a host eject of the on-board 3.5"
  was writing its file dropped the medium at once; if that write then failed
  the guest's writes were gone. The drive is reserved for the length of the
  commit, as the Disk II and the block bays already were.
- A quick load that is refused no longer destroys the undo of the previous
  load (the current machine was saved over it before the load was tried), and
  a load whose undo could not be saved no longer leaves an older one behind
  for Ctrl+Alt+0 to load.
- No floppy save is taken while the Disk II is writing to that drive. A
  forced sync (a mount into the other drive, `POST /disk/sync`) captured a
  half-written sector: a sector image refused it and left a stray
  `.recovered.woz`, a WOZ or NIB saved it torn. `/disk/sync` now fails saying
  the drive is being written to.
- A WOZ2 whose TRK records point their track data into the TRK table, or at
  another record's data, mounts read-only (it still reads): a guest write
  overwrote the track records. The 3.5" loader already refused that layout.

**Paths a session names, and the control server**

- A session never follows a recorded path on another machine: UNC, `\\?\`,
  `//host/…` and `/net/…` are recognised from their text, before any file
  call, for the disks (`--session-reopen-disks`) and for the Debugger's
  symbol and source-map files — which an ordinary load followed with no
  opt-in whenever the Debugger held no symbols. Disks kept on `\\nas\…`
  stay on their embedded copy; mapped drive letters are unaffected.
- `POST /session/load` and `/program/load` fenced the session file's own path
  and none of the paths inside it. Every recorded disk and debugger file now
  passes the same fence as a path given directly; a refused one is "outside
  the allowed folder" whether it exists or not.
- The server also holds `[::1]:port`. It listened on 127.0.0.1 only, so a
  local process could take the IPv6 loopback and collect the token of a
  client dialling `localhost`.
- A configured token is trimmed (a pasted trailing space failed every
  request, then armed the 429); a request body without `Content-Length` is a
  400 (it was dropped, so `{"kind":"soft"}` ran a hard reset);
  `GET /slot-log` is paged (`max=`, `returned` / `remaining` / `more`)
  instead of building a reply of hundreds of MB.
- libslirp backend: `uthernet_allow_loopback` opens the host's loopback and
  nothing else. 0/8 and 169.254/16 were behind the same test, so the opt-in
  also opened the link-local range (a cloud VM's metadata address) on
  libslirp < 4.9.6. Multicast (224/4) and 240/4 are dropped too; the DHCP
  broadcast to 255.255.255.255:67 is the one exception.
- Uthernet II / FujiNet N:: a refusal is logged once per cause. A guest loop
  retrying a fenced destination wrote tens of thousands of lines a second on
  the CPU thread, under `stateMutex`.

**Time**

- Passport MIDI is timed on the slot bus clock. Bytes were stamped in CPU
  cycles and converted with one clock, which no stream that crosses an
  accelerator's change of speed survives: with a Zip Chip a 200 ms rest was
  written to the `.mid` as ~161 ms or ~644 ms. `MidiOutByte::busTick`; the
  SDK hands it out (`Core::MidiByte::busTick`, `Core::midiBusHz()`) and the
  libretro core times RetroArch's MIDI driver by it.
- Playing a `.pom2rec` keeps the playing host's speed. The recording's paced
  clocks were applied to every sound source, so a recording made at x1 and
  played at x4 dropped three quarters of the sound. The machine clock and the
  accelerator ratio play as recorded; the pacing is the live one.
- Echo+ (TMS5220): slow motion below 10 % reaches the card (a 100 kHz floor
  refused the paced clock, so it played x1-pitch fragments); its session
  record no longer holds the host's sample rate (same layout, a constant).
- Slot bus divider: a pacing that makes the paced clock equal the bus clock
  (FASTChip 2 MHz at 50 %) no longer drops a bus tick of 6522 / 6840 phase.
- //c Plus: the IOU mouse counted its scanline in CPU cycles and stepped
  ~3.9 times too fast per beam line in fast mode. TransWarp on PAL: its
  slow-down windows are sized at the PAL clock (0.7 % long before).

**Threads**

- Loading a tape decodes the file detached and commits under `stateMutex`:
  the deck was written with no lock while a session save could be reading it.
- A profile switch cannot be restarted half-way. Its video-standard fan-out
  runs under the lock, and a rebuild gate defers a run request and refuses a
  program load or start (`/program/load`, `--run`) until its reset is done;
  both report the refusal instead of "run". Slot Config's Apply raises the
  same gate, and a `MachineHold` engaged during either rebuild keeps the
  machine parked after it (`start()` is hold-aware).
- Leaving disk turbo can no longer overwrite a speed change made at the same
  moment. A session load refused at its last check restarts the serial,
  VSDrive and FujiNet links it had stopped.
- Opening a zip with thousands of entries no longer freezes the UI (one
  central-directory walk; the `.m3u` matched through precomputed keys, 64 KiB
  and 1024 lines at most). A crafted cc65 `.dbg` no longer hangs the import.

**Debugger and inspectors**

- Step Back / Run Back no longer feed the Memory Heatmap: the replay cleared
  the map, then filed every replayed opcode fetch as a data read under a
  stale PC. Muted for the whole verb (`HeatReplayMute`).
- A Step Back whose run-up writes something a rewind cannot undo is abandoned
  with the present restored, as the main replay is, instead of landing behind
  the write.
- Premium SoftCard //e: with the A15 flip or the status read active, the
  listing, the Memory Viewers, Watch, the debug bank and the heatmap (cells,
  rails, Go to) follow the byte the CPU reaches. Not closed: a bank-qualified
  BPMR/BPMW below `$C000` cannot tell a flipped cell from the plain one, and
  a flipped write that lands in displayed aux video RAM is not in the video
  write log.
- A breakpoint armed from a Memory Viewer showing a physical bank is armed in
  that bank (it was `*:$addr`). The Debugger's assembler counts as a change
  by hand and ends an input recording. A Watch word at `$00FF` wraps in zero
  page. The SDK's hard reset clears the Disk II's copy of the IWM mode
  register, as the app's does.

**Host disk tools**

- `-t` decides whether a listing is tokenized: `-t T` keeps a `.bas` listing
  as text, `-t A` / `-t BAS` tokenizes a `.txt` one (it stored ASCII). An
  untagged `.bas` gets aux `$0801`, as the host folder gives it, so a BAS
  file no longer comes back at `$0000` after get + put; `pom2_dos33 get`
  names an Applesoft file `HELLO.bas`, as documented.
- A guest file that is itself AppleSingle round-trips: `get` tags it, `put`
  does not unwrap a tagged name (or with `--no-unwrap`). A DOS 3.3 name that
  ends like a tag (`A.B#062000`) is exported with its real tag added. The
  convention itself is unchanged.
- The Applesoft tokenizer treats a tab outside quotes, REM and DATA as a
  space (it was stored as `$09`: ?SYNTAX ERROR).

## 2026-12-01 — Inspectors, bank views and image import

- Compare video pages with a linked cursor, side by side or stacked. Each
  page has its own selector and scales to the available column width.
- Inspect a disk surface, track density and head position, or compare drives.
  Bank Viewers show memory regions in a grid or a horizontal or vertical bar.
- Import artwork for composite, Le Chat Mauve PAL/RGB or both, and preview
  the resulting Apple II bytes before applying them to the page.
- Capture AY register writes in the Mockingboard inspector and compare the
  AY-3-8910 and AY-3-8913 envelope and audio from the same capture.

## 2026-11-30 — Mockingboard inspector and Memory Viewer navigation

- Choose a Mockingboard slot and inspect six AY voices, VIA timers and
  interrupt flags, both AY register banks, and bus writes and strobes.
  The 4c shows one shared VIA. The Sound II's Speech tab reports VIA2 CA1.
- Double-click an instruction in a Memory Viewer's Code tab to follow its
  operand. Shift+double-click opens the target in another viewer. In Hex,
  Compare captures a bank or selection and lets you navigate between changes.

## 2026-11-30 — Grouik's three: several Memory Viewers with a real code view, sessions that come back stopped, one layout fewer

From French Touch's Grouik, who now debugs his demos in POM2 on a laptop.

- **Memory Viewers, up to eight at once.** Tools ▸ New Memory Viewer
  (`memviewer.new`) opens the first one closed; each docks and tabs like any
  panel and comes back where it was. A fixed pool of catalog rows
  (`MemViewer` … `MemViewer8`, hidden from the menus but persisted and
  captured by personal layouts) rather than windows made at run time: ImGui,
  imgui.ini and `UserLayouts` key everything on the window name, and eight
  fixed names needed no new mechanism. Viewer 1 keeps the old window's
  identity (`Memory viewer`), so a docked place carries over. Each viewer's
  choices persist in `memory_viewer_state` (`MemoryViewerPolicy.h`).
- **One lock per frame for all of them.** `DebugCoordinator` copies what the
  open viewers need under ONE `lockState()` (`captureMemoryViewerFrame`),
  taken by the first viewer actually shown; they draw unlocked, and what
  they ask — a byte typed in, a breakpoint, run to here — is applied after.
  The old viewer drew under the lock.
- **Hex view, rebuilt.** Fixed font; the bank of every row as the Debugger
  names it; the Apple II text attributes; 8 / 16 / 32 bytes or fit; the CPU
  view or a physical bank (main, aux / RamWorks N, LC banks, ROM, a card's
  ROM through its own side-effect-free peek); **the wheel moves three lines a
  notch** (it moved by whole blocks); drag selection with start / end /
  length; double-click follows a pointer, with back / forward; follow PC / SP
  / `($zp)`; a byte typed over in place (two digits commit and move on). The
  I/O page is shown `--` and never read; `$C000-$CFFF` cannot be typed over —
  the old viewer let a double-click edit write a soft switch. Changed bytes:
  the Watch window's rule. Dropped: the rows slider, the byte region colours,
  the bookmarks.
- **Code view = the Debugger's listing.** Its drawing moved, unchanged, into
  `DisasmListing.h/.cpp`; the Debugger passes its own scroll rule, gutter and
  line menu as hooks, a viewer its own, so a viewer's listing stands still
  while the Debugger's follows the PC. "Follow the operand" became
  `disasmFollowTarget` (DisasmNavigation.h) for both. The Debugger's stepping
  keys stay with the Debugger. The address menu everywhere gains *Show in
  the Memory Viewer*.
- **Sessions remember running or stopped.** The question: "if I stop at a PC
  and save the session, does the load resume at that PC?" It restored the PC
  and then RAN from it on a running POM2: the run state was in no session,
  and every load kept the mode the machine had before. Now a person's save
  writes the optional `RUNSTATE` core section (its own section: the
  `DEBUGGER` record is refused whole when it grows); saved stopped, the load
  parks the worker before the machine is replaced and leaves it stopped;
  saved running, it runs; an older session changes nothing. A scripted load
  applies it at the end of the sequence (`MachineHold::settle`). **`--stop`**
  ends any command line stopped with the Debugger open, wherever written; a
  `--run ADDR` then only sets the PC (`pointProgramAt`). HTTP: `"stopped"`
  on `/session/load` and `/program/load`, and in their replies.
- **The French Touch Dev layout is gone** (its namesake: "not much point in
  having it by default — everyone will make their own"). Previous layout and
  the personal layouts are that answer. Nothing stored a preset's id, so
  nothing breaks: the palette's `layout.frenchtouch` is an unknown command.
  Basic Dev now opens the Beam Inspector, the Page Monitor and the Memory
  Viewers as tabs behind the Apple II screen, the Debugger staying in view.
- Pinned by `memory_viewer_policy` (new), `memory_viewer_write_lock`
  (rewritten for the copy-then-draw contract, with the wheel),
  `disasm_navigation`, `user_layouts`, `cli_runner`, `cli_kiosk`,
  `session_machine`, `ai_control_server_smoke`.

## 2026-11-30 — Nothing the program sees depends on the host's pacing: the printer, the keyboard, VSDrive, the cassette

The owner's rule, completed: seen from inside the machine, nothing
distinguishes a x2 universe from a normal one. The speed menu, `--speed`,
slow motion, MAX and pause scale (or stop) the time of the whole machine and
its peripherals; only an accelerator speeds the 6502 alone. Sound was brought
under it in the entry below; this closes what a PROGRAM could see.

- **`pacing_invisible`, the invariant as a test** (new). Every catalog card
  on a //e and a ][+, a //c PAL's built-ins and the fresh-install maps, built
  by session_catalog's builder (moved, unchanged, into
  `tests/SessionCatalogSupport.h`), run the same program to the same emulated
  cycle at x1, x0.5, x2, x4, 10 % and MAX: the session captures must be byte
  for byte the same, and so must what the guest sent out (printer spools, the
  SSC's bytes, MIDI with its cycle stamps). Then the media-less catalog under
  a Zip Chip and a TransWarp (and the FASTChip //e) inside a x2 universe, the
  clocks asserted (the 6502 at accelerator x pacing, the cards' machine clock
  at the accelerator's alone); the printer's handshake; the keyboard's
  repeat; a recording made at x1 replayed at x2; and PAUSE, under which
  nothing moves. The host's pacing reaches the machine through one number,
  the tick budget; `EmulationController::runToCycle` (new) lands each twin on
  the same instruction boundary, so the test drives no wall clock at all.
- **The ImageWriter runs on the machine's time.** This **reverses** the
  2026-07-26 entry ("paper keeps moving while the guest is paused, turbo'd or
  rewound"). Until now the UI's frame loop fed and ticked it by ImGui's
  DeltaTime, and with the real handshake on (`imagewriter_backpressure`) the
  Grappler+'s ACK, the PIC's and the 1981 Grappler's BUSY dropped when the
  host's clock said so: at x2 the buffer drained twice as fast in the guest's
  time, a paused machine's printer went on draining, and with no GUI there
  was no mechanism at all. `PrinterMechanism` (new, a `MachineTimeDevice`) is
  driven by the CPU thread from every slice in BEAM cycles (the crystal, which
  neither the speed menu nor an accelerator moves); a back-pressured card's
  strobe hands the byte over at that instant (`SlotBus::syncPrinter`); while
  BUSY is held the slice ends on the cycle where the head can take its next
  unit, so BUSY falls — and the Grappler+'s /ACK interrupt fires — at the
  same emulated cycle at any pacing. `ImageWriter::advance` replaces the
  host-seconds `tick` (kept as a wrapper for tests): integer credit, no 1 s
  cap, no per-call budget, no stall watchdog — associative, so where a tick
  was cut never shows; catch-up and Instant keep their x1 rates as PRICES in
  machine time (16 KiB and 4 sheets per 60th of a second). The UI holds the
  printer's lock to draw and archive; the trace is buffered and written by
  the UI's pump. The noise follows the law (`PrinterSoundDevice` renders at
  the host rate over k). It prints k times faster at xk, slower in slow
  motion, not at all while paused, the same under an accelerator.
- **The keyboard's auto-repeat is the encoder's, in the machine's time.**
  It was the host's `GLFW_REPEAT`: at x2 a program saw half the rate. Now
  `Keyboard` repeats the held key itself, on the beam's clock: the //e on the
  third 16-frame edge after the press (32-48 frames, 534-801 ms at 60 Hz),
  then every 4 frames (15 Hz) — [B] Sather, *Understanding the Apple IIe*
  pp. 3-17, 3-19, 7-15; the //c and //c Plus on the fourth (0.8-1.07 s, [B]
  IIc Technical Reference Fig. 11-17 / 11-26); a ][ / ][+ never (the REPT
  key, [B] Apple II Reference Manual 1979 p. 6-7). Host repeats of keys
  routed to the machine are dropped, the composed character too; the
  gamepad's D-pad is a held key now, not a 350/60 ms host timer.
- **VSDrive is a peripheral of the machine.** Its thread drained the SSC on
  the host's clock and dropped the answer whenever it was ready. Now the card
  hands each byte to the server as it leaves the 6551 at the line's rate in
  machine cycles (`SerialMachinePeer`) and sends the answer back at that
  rate; the images are served from memory and a write is committed to the
  file — flushed, synced, in order — by the transport's writer thread, off
  the machine's lock (retried and logged on failure, as the block devices'
  autosave). A telnet or serial peer is the real world and keeps its time.
- **The cassette.** The program tape counted CPU cycles: under a 4 MHz Zip
  it played four times too fast and a SAVE recorded pulses four times too
  long. It counts beam cycles now (`Memory::cassetteAdvanceCycles`), its
  monitor at the clock without the accelerator. The audio-file deck — open
  for the owner until today — follows the law: at xk it plays k times faster,
  pitch included, and it stops on pause.
- **Found by the walk, fixed at the root.**
  - **The accelerator's change of speed** took effect at the next CPU slice,
    and where a slice started was the host's pacing: the beam and bus clocks
    mapped the same CPU cycles differently at x1 and x2. Every change now
    ends the slice at the instruction that makes it (`Memory::
    requestSliceEnd` from the Zip / FASTChip access, the TransWarp's slot
    window and `$C074`; a slice cut where a slow-down window runs out:
    `speedChangeAt`), so the new speed starts on the next instruction
    boundary at any pacing — sooner than the up-to-4096-cycle lag of the
    per-chunk sampling before it. A Z80 card holding the bus (SoftCard, ALS)
    runs in its smallest steps while a speed can change, and a change its own
    access makes ends the slice there too: the ALS card under a TransWarp
    diverged at 10 % until then (its CPU-cycle conversion and 60 Hz deadline
    took the new clock where the tick happened to end).
  - **The Echo+ (TMS5220) record depended on the pacing** (the walk's only
    failure on its first run: from byte 269, its first PSG synthesiser).
    The synthesisers, the host-sample phase and the DC blockers are host
    side, advanced per host sample: a session writes them neutral
    (`appendSessionState`; the rewind form keeps them). And the TMS5220's
    8 kHz steps, which TALK STATUS / BUFFER LOW / BUFFER EMPTY report to the
    guest, were accumulated in pieces cut at host-sample boundaries: they
    count machine cycles alone now. The Porte Parole's REQ and the SSI263's
    A/!R and IRQ were already on machine time.
  - **The IWM's drive-disable pulse** ran at each worker tick's end; it runs
    on the 4096-cycle grid of the absolute counter now.
  - **The Passport MIDI's `.mid` file** was timed at the paced clock (a
    recording at x2 played twice as fast); it uses the machine clock.
- **Left as they are, said so** (the outside world): a clock card's calendar
  date keeps the real one under pause and slow motion; a real network or
  serial peer, a host synthesiser's pitch, the hand on a joystick or mouse.
  Audible departures with no guest consequence: under MAX k is 1 (x1 pitch,
  the backlog dropped) and the disk turbo keeps the speed menu's k.
- **Texts.** The speed labels said "2x (2.05 MHz)", an accelerator's unit:
  "2x whole machine" now, the tooltip saying the difference; `--speed` /
  `--cpu-max` help, the stale 17045 / 20313 figures, the controller's and
  `HostPacing.h`'s comments.
- **Pinned.** `pacing_invisible` (new; besides the menu's speeds it cuts
  time adversarially — single-instruction slices, then a budget changing
  every tick through primes from 1 to 16381 — and requires the same state;
  it caught the printer's first byte: a new source's first drain adopted
  everything spooled as old backlog, the byte just strobed included, or
  not, depending on whether a slice had ended before the first strobe —
  the drain now adopts only what came before the access, every printer
  card's strobe syncs the mechanism, and a status read under the handshake
  brings it to that instruction. A strobe that schedules a new deadline
  ends the slice so the Grappler+ delivers the same ACK interrupt even when
  the guest never polls the card);
  `host_pacing_law` (+ the printer
  mechanism's associativity, its noise at x2 and 50 %, the cassette deck at
  x2, the tape under 4x); `vsdrive_serial` (the exchange on the card's
  cycles); `device_standard_clock` (the deck handed k).

## 2026-11-30 — The speed menu speeds up the whole universe: tempo AND pitch, every card

The owner's ruling, for all cards: "at x2 it is the time of POM2's WHOLE
universe that speeds up, so speech and the SSI263 must be x2 as well". The
speed menu (x2, x4), `--speed`, slow motion and MAX are host pacing: the guest
cannot tell, so what one hears under pacing k is the x1 machine played k
times faster, like a tape. An accelerator (Zip Chip, FASTChip, TransWarp, the
//c Plus's 4x) is machine state and moves nothing. This **reverses** the
2026-11-09 choice ("Audio event replay and its buffer lag follow the menu
too, with AY tone pitch preserved"; v1.2.1's notes: "Music keeps its
pitch").

- **The sources disagreed.** At x2 the speaker, the cassette monitor, the
  S.A.M. and the Echo+'s TMS5220 rose an octave; the Mockingboard, Phasor,
  MEGA Audio and Echo+ AYs, the A.L.F.'s SN76489s, the SSI263s (Sound II,
  Echo, Phasor) and the Porte Parole kept their pitch while their tempo
  doubled — the Porte Parole by dropping half of each word to its backlog
  rule, the Echo's SSI263 by cutting each phoneme short — and the drive's
  motor hummed at x1 while its seeks changed sample class.
- **One mechanism** (`HostPacing.h`). Every source renders EMULATED time, and
  k enters only at the conversion to host samples: k =
  `hostPacing(setCpuClock, setMachineCpuClock)`, the ratio of the two clocks
  the controller already fans out, computed by that one function. The AYs
  clock their generators on the replay clock (`replayClockHz`, k x the bus);
  the SSI263 renders its three voices at the host rate over k; the Porte
  Parole resamples to it; the Echo+ AYs advance k times the ticks a sample;
  `StockTimeline` (S.A.M., A.L.F.) stamps against the MACHINE clock and
  replays at the standard times k — the S.A.M. was right by accident (a DAC
  level has no pitch), the A.L.F.'s latch-collision count no longer depends
  on the pacing; the drive sounds get `setHostPacing(k)`, play every sample
  k times faster and classify steps in the machine's milliseconds. DC
  blockers, ramps and backlog leads stay in host time (slow motion holds no
  level). Nothing in a card record depends on k.
- **x1 is bit for bit what it was**, and so are MAX and the disk turbo,
  where the two clocks are one number and k is exactly 1.0; there each source
  keeps its backlog rule (x1 pitch, what cannot be played in time dropped).
- **Faster than x1, each source averages what a host sample spans** where it
  picked one value at x1 (the SSI263 recorded and native voices, the
  TMS5220, the MEA8000), as the AYs, SN76489s and DACs already did; an AY
  note that x4 pushes past the host's Nyquist aliases at about the level an
  x1 note above 22 kHz does.
- **The Super Serial Card's idle transmit interrupt counted the paced
  clock**: at x2 a 9600-baud line ticked at 4800 in the guest's time. It now
  counts the machine clock; the socket keeps its wall-clock pace.
- Not covered, by design: the AY Keyboard and SFX tools, MIDI notes' pitch
  (a host synth: their tempo follows k). Not covered by this change: the
  cassette's audio-file deck (a host player the machine cannot read; whether
  the law reaches it is open) and the printer, still host-paced here
  (`PrinterSoundSink.h`) — the owner ruled the same day that it follows the
  machine's time too: k times faster, stopped on pause (the entry above,
  "Nothing the program sees...", with the audio-file deck).
- **The rule, in one sentence** (owner, 2026-11-30): seen from inside the
  machine, nothing distinguishes a x2 universe from a normal one. An
  accelerator inside a paced universe multiplies with it (x4 in x2: a 6502
  at x8, everything else at x2).
- **Pinned.** `host_pacing_law` (new): the Mockingboard, Phasor, speaker,
  S.A.M., A.L.F., Echo SSI263, Porte Parole and Echo+ at x0.5/x1/x2 (pitch k,
  tempo k), under an accelerator (nothing moves), at x1 with one clock and
  with two (identical), slow motion 0.1 % (finite, no stuck level), and the
  SSC at x2. `floppy_sound_smoke` (the spin-up at x2 is the x1 one
  compressed; a 40 ms seek stays a seek at x0.5), `device_standard_clock`
  (the drives are handed k), `mockingboard_audio_quality` (purity at x4 now
  measured an octave and two up).

## 2026-11-30 — The ThunderClock+ saves under an accelerator; a MIDI byte restores to the cycle

Two defects found by reading during the session ratchet work, then a pass of
the ratchet with an accelerator engaged, which found more.

- **A ThunderClock+ session saved with an accelerator running was refused
  by its own loader.** The card counted TP in the machine's (accelerated)
  CPU cycles: the right rate in real time, but a record holding a
  half-period no validator — a detached card at the standard clock — could
  reproduce ("invalid session card state"). The uPD1990AC runs off its own
  32.768 kHz crystal ([B] NEC 1983 p. 792), so TP and DATA_OUT are now
  counted in cycles of the video standard's clock, converted from CPU
  cycles at the machine's rate with the fraction carried: the same record
  under any accelerator, the carry its third optional tail (62 bytes).
  Stock machines convert nothing and write the same 54 bytes as before.
- **A Passport MIDI character could end one tick early after a load.** The
  MC6850's record held the time left on the character in 1/16 bus tick,
  truncated, and its clock restarted at 0: a character ending less than
  1/16 tick past a whole tick (NTSC, from the 334th back-to-back MIDI byte;
  PAL ÷1 8N2 from the third) lost a tick. The chip's bus time and the
  character's end now follow as IEEE doubles, restored bit for bit; a record
  without them loads as before and stays canonical. The CCS 7710 does not
  share the chip: its 6850 is untimed (`Ccs7710Card`), with nothing to lose.
  The 6840 counts whole clocks. A session load's MIDI silence now empties
  the sender's queue at once instead of when the sender wakes, which could
  have dropped the restored character with the old ones.
- **The Passport followed the speed menu's pacing.** It had no
  `setMachineCpuClock`: at x2 its 6840 and its line ran at half the
  machine's rate.
- **A loaded machine started on the wrong clock.** Every card record is
  counted in the clock its card ran at, but a rebuilt machine took them on
  the stock clock until its first chunk, and a machine loaded in place on
  whatever its own accelerator was doing (a Zip Chip, FASTChip or TransWarp
  slowed or sped up since the save, the //c Plus's 4x in a slot slow-down):
  the Porte Parole recaptured differently, the Workstation Card refused its
  own pacing (an in-place load then fell back to a rebuild, dropping the
  host links of every other card), and the ALS CP/M Card, the AppleWin mouse
  and the SSI263s (Sound II, Echo) ran off the saved timeline. A session now
  records the accelerator multiplier the cards last ran at, and
  `restoreSession` puts it back once the core is restored and before the
  first card record (`SessionClock`) — one order for both paths; the
  Workstation's remainders are checked against that clock, not the live
  card's. Only the accelerator is the session's: the speed menu, slow motion
  and MAX are the host's pacing and stay as they are. A refused load never
  reaches that step, so the running machine keeps its clock.
- **The slot-bus dividers' carries were not saved.** Under an accelerator a
  CPU cycle is a fraction of a bus tick; the Mockingboards, the Passport,
  the 68705 mouse, the E-Z Color and the Disk II's motor clock carry the
  remainder (`SlotBusClock`). A new optional core section, `BUSCLOCK` (the
  multiplier, then the eight carries), written only when they are not the
  stock values, puts them back; an older POM2 skips it.
- **The speech chips count the machine's time, not the speed menu's.** The
  Porte Parole's MEA8000 (its own 4 MHz quartz), the SSI263s of the Sound
  II, the Echo and the Phasor (XCK = phase 0) and the Echo+'s TSP5220C
  (640 kHz) counted the paced clock: under x2 or slow motion their phonemes
  and frames ran off the guest's time, and a session saved at one pacing
  was another timeline at the next. They now count the machine clock (an
  accelerator's, never the pacing); at x1 nothing moves. At x2 the SSI263s
  and the Porte Parole then kept their pitch at the machine's pace while the
  TMS5220 sped up like the speaker — reversed the same day: every source
  now rises with the speed menu (entry above). `CLAUDE.md`'s line on SSI263 phoneme lengths
  says which clock.
- **A load keeps the host's pacing.** A rebuild reset the speed menu, slow
  motion and MAX to the profile's 1x; it now keeps them as the factor of a
  frame they are (x2 stays x2 from NTSC to PAL).
- **A load during a recording or a playback of host input** ends it first
  ("the machine jumped in time"), as it always did after the load: a
  playback pinned the clock to its recording's and left the load inexact,
  and a recording would have logged the load's clock change before its last
  entry.
- **Both refusals.** When the running machine could not take a session in
  place and the rebuild refused too, only the rebuild's reason showed; both
  are now named, the in-place one first. A guest that touches $C020 starts a
  cassette recording, which a load still refuses to discard: the SoftCard's
  Z80, running whatever the RAM holds once it has the bus, reached $C02x
  through its window on the Apple's I/O page in one of the in-place walks,
  which now clears the recording as the user is told to.
- **Pinned.** `session_catalog` walks the ThunderClock+ (TP armed) under each
  accelerator on an NTSC //e, a PAL //e and a ][+, and every media-less card
  on an accelerated //e and ][+, each capture asserted fast; the Passport's
  stimulus keeps a character in the shifter at the capture. `clock_card_smoke`
  checks 2048 pulses a second from 0.4x to 3.9x and the stock card's record;
  `passport_midi` captures at every cycle of the target characters and
  restores to the cycle on NTSC, PAL and under an accelerator, the old form
  still loading. In place: every media-less card on the Zip Chip //e and the
  TransWarp ][+ is saved fast and loaded into the same machine running slow,
  and the other way round — the load in place, the recapture the saved bytes,
  in step with a rebuilt machine; the speed menu x2, slow motion 50 % and
  0.1 % and MAX survive such a load byte for byte on a machine with every
  speech chip, and a rebuild from NTSC to PAL; a recording and a playback
  end at the load; a malformed `BUSCLOCK` is refused with the machine's bytes
  and clock unchanged. `porte_parole_card`, `echoplus_card_smoke` and
  `echoplus_tms5220` pin the speech chips' clock.

## 2026-11-30 — Every card saves, and a session takes a ninth of the room

The owner's ruling: a session can be saved with ANY card in the slots of a
][, a ][+ or a //e, rebuilds the right machine, and keeps only what the
cards need, without wasting memory.

- **A ratchet, not a list.** `session_catalog` walks every key of the slot
  catalog (`kCardTypes`) on every profile, built the way the application
  builds it — `SlotConfigurationCoordinator::resolve` and `buildResolvedPlan`,
  `SlotCardFactory::create`, `restoreMediaFromSettings` — runs a few frames,
  saves, loads into a fresh machine of another profile, recaptures
  byte-for-byte and runs both side by side. Plus every Chat Mauve model,
  configured cards, write-back opt-ins flipped away from the default, the
  No-Slot Clock, Zip Chip, FASTChip, RamWorks to 8 MB, the Premium SoftCard
  and the fresh-install maps; the media cards under both write policies in
  one process (a test seam, `ScopedMediaWriteDefault`).
  A refusal fails with the card's name. A card added to the catalog is walked
  with no edit to the test, and one no profile can round-trip fails it.
- **Why the factory builds every card now.** Slot Config constructed twenty
  cards by hand inside `MainWindow_SlotConfig.cpp`, where no test could reach
  them — a test building "the same" card would have been a copy free to
  drift. `SlotCardFactory::create` takes the settings (`Request::settings`)
  and does the construction and configuration for every key; Slot Config
  keeps only the wiring. The Liron and TransWarp dumps now come through the
  factory's resource locator, like every other card's.
- **Found by the walk's design: the Video-7's switches.** Its text colour is
  DIP switches on the board, like the Grappler+'s and the SSC's, but it was a
  setting the session did not carry — a Video-7 set to green came back white
  on another computer. Chat Mauve identity byte 2 since (written only off
  white, so older sessions read the same; an older build refuses it), and the
  desktop's session publish no longer overwrites it from the settings.
- **Compressed, file version 8.** A session was stored whole: 684 KB for the
  fresh-install //e with a DOS 3.3 disk, 11 MB with RamWorks 8 MB — mostly
  zeros and the power-on `00 FF` fill. The version-7 records now travel as one
  zlib stream: 110 KB and 125 KB. POM2's own DEFLATE (`ZlibStream.h`): the
  core library — SDK, libretro core, browser — had no inflater, and a file
  format should not hang on stb's image code. Deterministic (the round-trip
  tests compare bytes), bounded before it allocates (the 32 MiB content
  budget, the stated length, Adler-32 and the file CRC), outside
  `stateMutex` like the encoding always was; the rewind ring never uses it.
  Version-7 files still load; a POM2 older than this refuses a version-8 file
  as "unsupported session version" instead of misreading it.
- **A floppy stored once.** A writable nibble disk was in a Disk II record
  twice — the runtime blob's capture (the rewind's copy) and the media
  record — 32 KB each compressed, too far apart for DEFLATE to notice. The
  session now writes a flag and the identity in place of the first copy and
  rebuilds it from the second at load, before any check: the restore reads
  what it read before. The rewind and the SDK state are unchanged; files
  saved before load as they did. Fresh install 110 KB → 78 KB, both drives
  full 175 KB → 110 KB.
- **Found by the ratchet on its first run: the Porte Parole on PAL.** Its
  record states the CPU frequency its quartz remainder counts in; the
  loader's detached validator ran at the NTSC nominal, rescaled the record
  and rewrote it at another clock, and refused every Porte Parole session
  saved on a PAL //e as "invalid session expansion card state". It is now
  checked at the clock it states. The walk now starts every sound engine
  before saving — an idle chip could hide the same kind of bug.

## 2026-11-29 — Paths are UTF-8 in every binary: the libretro core, the host tools, the tests

A path such as `C:\Users\Jérôme\demo\part5.bin` opened in POM2.exe only
because its manifest makes the process code page UTF-8 (Windows 10 1903+).
Everywhere else on Windows — the libretro core inside RetroArch's process,
`pom2_headless`, `pom2_corpus`, `pom2_disk` / `pom2_prodos` / `pom2_dos33` /
`pom2_cpm`, the test programs, and POM2.exe itself on an older Windows — a
narrow `std::filesystem::path(std::string)`, `path::string()`, `fopen`,
`std::ifstream(std::string)` or `getenv` read the ANSI code page: a name
outside it opened `?`, and MSVC's `path::string()` threw.

- **One rule, one helper** (`src/Utf8Path.h`, docs/dev/host-utf8-paths.md § UTF-8 paths (`Utf8Path.h`)): a
  path held as text is UTF-8 everywhere; `pom2::fsPath` turns it into an OS
  path, `pom2::utf8` turns one back, `pom2::fopenUtf8` opens a `FILE*`,
  `pom2::envPath` reads a path from the WIDE environment. Identity on POSIX.
- **The sweep was found by the compiler, not by grep**: a syntax-only pass
  over every translation unit with a patched `<filesystem>` and `<fstream>`
  that refuse a narrow path (and mark `path::string()`), iterated to zero —
  about 950 sites in 118 files, implicit conversions included
  (`fs::exists(str)`, `dir / str`, `const fs::path p = str`), then the
  Windows-only and browser-only branches by hand. Third-party openers:
  stb_image / stb_image_write built with `STBI_WINDOWS_UTF8` /
  `STBIW_WINDOWS_UTF8`, miniaudio through `ma_decoder_init_file_w`.
- **Every `main` reads its arguments as UTF-8** (`src/Utf8Args.h`:
  `GetCommandLineW` + `CommandLineToArgvW`), rather than giving every
  executable a manifest: it works with MSVC and MinGW, on every Windows, with
  or without a manifest, and needs no resource step per target.
- **The libretro core** needed no 8.3 short-name fallback any more:
  `sdkPath` is `pom2::utf8` (libretro hands cores UTF-8, `libretro.h`
  `retro_game_info::path`).
- **The AI-control path fence** reads `USERPROFILE` from the wide
  environment and compares canonical OS paths, never ANSI text.
- **Proven where Windows runs**: new `utf8_paths` (portable, so in the
  Windows CI job, under the runner's own legacy ANSI code page — a test
  binary has no manifest) works in a folder named `é ü ø Ж 日本`: atomic
  write, read back, list, rename, remove, `fopenUtf8`, the environment, a
  disk image mounted, a session saved and loaded, a PNG written, the fence.
  `pom2_libretro_utf8` drives the real core through ctypes with its system,
  save and content folders so named. `key_chord_policy` and `cli_kiosk` joined
  the Windows job too (16 portable tests).
- **It cannot rot quietly**: `tools/check_utf8_paths.sh` (Linux CI job, with
  a `--self-test`) refuses a new `.string()`, `fopen(`, `fs::path(text)`,
  stream on `.c_str()` or `getenv` of a path outside the helper.
- Not covered: paths longer than 260 characters on Windows (they need the
  longPathAware manifest AND the system switch; POM2.exe has the first only).

## 2026-11-29 — The rest of the MEGA Audio: the A.L.F. Apple Music II and a four-DAC S.A.M.

**What a MEGA Audio owner has is now all in POM2.** a2heaven's card emulates
two Mockingboards (`megaaudio`, earlier today), an A.L.F. and four S.A.M.
DACs; the last two are now catalog cards, `alf` and `megaaudio_sam`. The
guide's own example is `--slot 1=megaaudio_sam --slot 2=alf --slot 4=megaaudio
--slot 5=megaaudio` (DEV § MEGA Audio). The board's control panel, its
speaker pass-through and its LEDs stay unmodelled.

**The A.L.F. Apple Music II / Music Card MC1** (`AlfMusicCard`, the chip split
like the AY's: `Sn76489.h` registers on the CPU thread, `Sn76489Synth.h`
generators on the audio thread, the AY's DC blocker, the S.A.M.'s stamping).
Three SN76489N, nine voices. Built from ALF's 1983 manual and the card's
schematic (Apple II Documentation Project), which **overrule MAME's
a2alfam2.cpp @ mame0289 three times**: the chips are clocked by Q3, twice
phase 0 — MAME's 1 020 484 Hz plays the card an octave low and reaches a C1
the manual says it has not (ALF's own formula: 63920/D Hz, lowest note C2);
`$C0n1` is the RIGHT chip and `$C0n2` the MIDDLE one — MAME swaps them; and a
read is the floating bus — the card has no driver, MAME returns the last
byte. A3 is not decoded (`$C0n8-$C0nF` mirror), no ROM, Apple RESET does not
reach the chips, and power-on is the drone ALF's manual warns about (full
volume until a program silences it). The chips' READY never stalls the 6502
(it is not on RDY): ALF's software spaces its writes by 18 cycles, and a
write inside a chip's 16-cycle load is counted, not modelled ([F]: what the
shared 74LS75 latch then delivers is unknown) — which also shows that ALF's
spacing is too short under a TransWarp. Session kind 45. Pinned by
`alf_music_card`: the noise register bit for bit against the SN76489's
measured taps, pitch on NTSC, PAL and under an accelerator, the attenuator,
stereo, the protocol's edge cases, snapshot and session.

**The MEGA Audio's S.A.M. has four DACs** (`SamCard::Variant::MegaAudio`):
`$C0n0-$C0n3`, as the guide says. Where it is silent, Drum8 — the drum machine
the guide names — decided: its author describes the card's DACs as "mixed in
hardware to left/right/left/right", and the AppleWin fork he wrote Drum8 on
mirrors `$C0n4-$C0nF` by `addr & 3` ([D] @ d69d7832), so a program written
for the original S.A.M. still sounds (on DAC 0, the left). The guide's "S.A.M.
outputs only in right channel" is left as an open [F] for a MEGA Audio owner
to settle. Its four latches are saved (session kind 17, identity `01`) and
restored HELD (`Dac8Audio::resetHolding`, the DC blocker settled on the level)
rather than dropped to `$00`; the original S.A.M. keeps its documented
audio-only contract. The stock-timeline stamping both cards share moved out of
`SamCard` into `StockTimeline.h`. Pinned by `sam_megaaudio`.

Not exposed in the SDK or the libretro core, like the original S.A.M.: the SDK
snapshot format names each card it carries, and these two would need a section
of their own.

## 2026-11-29 — The fresh-install machine saves as a session

**The default //e could not be saved.** Its slot 1 (Grappler+) and slot 4
(Mouse Card) had no session record, and slot 5 joined them as soon as the
ROM download fetched `roms/liron.rom`, because a SmartPort card on Apple's
Liron dump was refused. A demo writer's first `--session-save` failed.

Five kinds join v7, appended after Passport MIDI: 22 the AppleWin-model
Mouse Card, 23 the 68705 Mouse Card, 24 the Grappler+, 25 the Grappler of
1981, 26 the Apple Parallel Interface. A build older than this refuses them
with "invalid session card record" (its kind bound), so the version stays 7,
as for Porte Parole and Passport MIDI. Each identity embeds the card's
firmware, so a restore needs none of `roms/`. The SmartPort card's identity
gains a first-byte 2 carrying the 4 KB Liron dump: the dump was never more
than the slot page's identity bytes and the `$C800` bank under POM2's HLE
overlays, so the runtime record is the same and nothing else had kept it out.

Two things the rewind blobs did not settle. The AppleWin mouse's own 60 Hz
timer (the default, and not on the PAL beam) restarted its period on a
restore, moving the VBL interrupt: its session form appends the next edge as
a CPU-cycle stamp, which the restored cycle counter keeps valid; the rewind
blob is unchanged, because the SDK state embeds it. And the host pointer is
not machine state, but a mouse the load BUILT started its host counters at 0
while the GUI's ran on: the next motion jumped the cursor by up to 128 units.
`reconstructSession` now seeds every mouse with the counters the host last
routed, no motion, and the button the host holds (the //c IOU mouse had the
same jump and is seeded too). The parallel cards refuse a capture while a byte
waits for an offline or busy printer — printing it on load would be host
output from a session, dropping it would hang the guest on its /ACK — and
the printer side of the cable (paper, buffer, escape parser, line levels)
stays the host's. Pinned by `session_cards` (no ROM needed; real dumps used
when present). Its first run found a Grappler+ bug: the card derived its IRQ
line against a private copy of the level, and unplugging releases the bus
line without touching that copy — so a card moved between machines (a
session reconstruct restores it on a candidate machine first) came back with
its status byte saying IRQ and the line down. `updateIrq` now compares
against the line the bus holds.

**Six more cards, and two rebuilt as themselves.** POM2's synthetic printer
card, VidHD, Saturn 128K, the Videx Videoterm and UltraTerm and the E-Z Color
(kinds 27-32) save too: their rewind blobs were already the whole bus state,
and the identity now carries what rebuilds them (the Videx firmware and
character sets, the E-Z Color's interrupt jumper). The expansion Super Serial
Card saves with Apple's EPROM when it runs it (serial identity 2). The
CFFA3000 used to come back as a plain SmartPort card, which numbers its
devices as a cable chain: it is rebuilt as a CFFA3000 now (SmartPort identity
3). The desktop puts a restored card with its own picture back on the
display, as Slot Config does.

**The cards wired to the outside world, and the cable unplugged.** The
Uthernet I (kind 42), the Uthernet II (43) and the FujiNet relay (44) save,
and a Super Serial Card no longer refuses a save while a listener, a telnet
peer or a VSDrive host is live (owner's ruling). The card's bus-visible state
round-trips; the host side of its cable — connections, listening sockets, the
NAT's flows, the relay — is never put back as though nothing had happened: a
loaded card is what the guest would find had the cable been pulled at the
save and plugged back in at the load, and "pulled" is what each device
already shows when its link goes. A W5100 connection comes back SOCK_CLOSED
+ Sn_IR TIMEOUT (the datasheet's lost-peer answer) with the bytes already in
its RX ring still readable; its UDP, INIT and LISTEN sockets get a host
socket back through the guest's own OPEN / LISTEN path on the card's first
access, so the LOADING host's loopback fence decides — no record can carry a
connection, and none can be "already connected" to 127.0.0.1. The CS8900A
keeps the frames in its 4 KB buffer, the SSC its RDR byte and the DCD/DSR
edge a hang-up raises, the FujiNet answers "no device" until a transport
reconnects. The transform is applied at capture, so a recapture is
byte-identical. Why at capture and not at load: the file is then exactly the
machine a load gives, and the decoder can refuse any state no unplugged card
can be in rather than trust a loader to demote it.

Two bugs went with it. A restored Super Serial Card (the //c ports included)
came back with no keyboard bridge and no transport, so its "Start listener"
could never work; network cards had no backend, socket factory or settings at
all. The runtime now gives every rebuilt card what any plug site does, and
the desktop applies its settings on top through `NetworkCardSettings.h` —
moved out of Slot Config unchanged, so the two cannot drift — then starts
links and listeners with the lock released. And a load that replaced a
machine with a live SSC listener or FujiNet link was refused ("stop the
outgoing serial transport first"): it now joins those workers first, with no
lock held, once every other check has passed; the Uthernet cards, which have
no worker to join, no longer block a replacement either. Pinned by
`session_cards_net` (no real network: a fake W5100 socket factory, loopback
backends, a fake SSC transport).

**The cards with their own processor.** The Microsoft SoftCard (kind 33),
SoftCard II (34), ALS CP/M Card (35), PCPI Applicard (36), the Premium
SoftCard //e in the //e auxiliary slot (37), the Workstation Card (38), the
`liron` card at silicon level (39), the DAN ][ (40) and the CCS 7710 (41)
save. The second processor resumes on the instruction and the cycle it was at:
the record is each card's rewind blob — the full Z80 or 65C02 register file,
the card's own RAM (64 KB per Z80 card, stored once; the Premium SoftCard's
is the //e's aux RAM, already in the core) — plus what a rewind could afford
to restart and a session cannot: the Z80's T-state debt to the CPU clock, the
SoftCard's and ALS's fraction of an accelerated cycle and the ALS's place in
the Apple bus cycle, the Workstation 65C02's debt to its next slice and its
clock remainder. Firmware rides in the record (the Workstation's 64 KiB dump
in its state, over the identity's 16 KiB bound). A Liron bus transaction in
flight resumes: its pending WRITE names its disk as a bay rather than a mount
id, so the data packet that arrives after the load lands on the session's
copy of that disk; an empty bay's write-back opt-in travels too, because the
empty 3.5" image behind a Sony mechanism sets its write-protect sense — left
to the process default, a bay set otherwise (found running under ctest's
`POM2_MEDIA_WRITE_DEFAULT=protected`) produced a session its own loader
refused. The CCS 7710 keeps its 6850 and loses the bytes still on
the line (the cable is unplugged at a load, as for the network cards); POM2
attaches no LocalTalk network to the Workstation Card, so it has no link to
drop. Three fixes went with it. The ALS card's 60 Hz deadline was dropped on
every time jump, so a session load — and a rewind — moved its next tick by up
to a period; it is now dropped only when it lies more than a period ahead of
the counter. A disk swapped under a DAN ][ WRITE after a load (`--mount`,
reopened source disks) let the rest of the block land on the new disk; it
now goes nowhere, as the interrupted-transfer rule says. And the Workstation
Card blocked a machine replacement for a host worker it never had. Pinned by
`session_cards_cpu` (synthetic ROMs, each card's processor running a loop the
6502 reads, the restored machine side by side with the original).

**A recording made with a mouse now plays back the mouse it recorded.** A
`.pom2rec` Mouse entry is the host's running counters, which a mouse turns
into motion as a difference from the last ones — and at playback the first
entry was measured from the PLAYING host's pointer, so the guest's cursor
jumped and the recording failed its next fingerprint. The Start entry now
keeps the baseline the mice were seeded with when recording began (counters
and button: a recording started mid-drag replays the drag), and the playback
seeds the same one; the live pointer, dropped while it plays, is handed back
to the mice at the end without a jump. Delta entries were the other option;
absolute counters plus one baseline are exact and keep the entries what every
feeder sends. `.pom2rec` has one format, version 2, with no older reading
path (nobody had used the feature yet): the Start entry always carries its
levels and the baseline, and a file of another version is refused with a
message asking for a new recording. The AppleWin card's priming poll also
stopped discarding motion banked after a seed. Pinned by `input_recording` (a
guest polling the card through its PIA, played under a different, moving
pointer on every fingerprint, and off the recording once its baseline is the
playing host's; the 68705 and //c IOU mice seeded at both ends).

## 2026-11-29 — The Mockingboard 4c has one 6522; the MEGA Audio as a card; which card French Touch timed on

**The //c's Mockingboard 4c was a two-VIA Mockingboard A/C on another
connector. The real board has ONE 6522.** mb-audit's single-6522 test
(DDRB/DDRA written through `$C48x`, read back through `$C40x`) takes that
branch on a real MB4c+ (issue #39, 2025-08-10), and Tom Charlesworth notes
there that MAME's two-VIA 4c identifies as a "C". French Touch say what it
costs: DIGIDREAM's //c player (03/2020) programs the two AYs "sequentially
because there's only one 6522"; DIX's `MENU/player_fym.a` comments that both
AYs opened at once give "a mono sound" on a 4c; and Grouik (French Touch),
e-mail of 2026-11-29: players that open both AYs' ports, send to both, then
close both do not work on an MB4c.

`MockingboardCard::setMockingboard4c(true)` now seats the 4c / 4c+: one 6522
behind both halves (one T1, one T2, one IRQ), the two AYs on its port A,
A7 of the ORB/DDRB store naming the AY (the other held inactive), AY-3-8912s.
Slot Config, `Pom2Core::attachMockingboard` on a //c and a session restore
onto the //c's connector apply it; nothing is added to the snapshot (the
steering is each AY's `prevCommand`). How the CPLD steers the AYs is not
documented — the model is graded F, chosen as the smallest one that
reproduces every French Touch observation; docs/dev/audio-mockingboard-4c.md § Mockingboard 4c and 4c+ (one 6522) has the
two read-back sequences a real card would settle it with. **What changes for
users of the browser's //c**: nothing for DIX (its menu player writes the
same byte to both AYs, and only DIGIDREAM's //e branch uses the second
6522's timers); a player that sends two different bytes with both AYs open
now plays mono, as on the card. Session restores onto the //c's connector
also get the 8912 read-back, which they had been missing. Pinned by
`mockingboard_4c_bus` (new); `iic_mockingboard_4c` boots DIGIDREAM on it.

**Which card French Touch timed on: a real Mockingboard.** Grouik's own
statement (e-mail of 2026-11-29): their code is timed on real Mockingboards
(8910 or 8913). His first card was a MegaAudio, whose 6522 interrupts one
cycle late; that was found and fixed in June 2020 (AppleWin #796). So
nothing moves in POM2's 6522 — it stands on the WDC data sheet, mb-audit on
real 6522s and French Touch's code — and the rule is practical: calibrate on
the current build of a title, not on a disk image dated before that fix.
The comments say so (`Via6522.h`, docs/dev/audio-mockingboard.md § Mockingboard: 6522s, bus, interrupts, clocks, § beam history),
and that the DIX repository's TRIBU no longer reads the counter. The DIX
loader's "IRL" ranges were read on a real 6522: a MEGA Audio's T2 always
reads `$00FF`.

**The MEGA Audio, with its one-cycle bug** (owner's decision). Catalog key
`megaaudio` (`--slot N=megaaudio`, `MockingboardModel::MegaAudio` in the
SDK, `megaaudio` in a corpus manifest and the libretro sound-card option):
one of the two Mockingboards a2heaven's MEGA Audio emulates, each in a slot
of its own as the card's control panel places them ([B] *MEGA Audio User's
Guide* v0.01, 2017-11-26) — plug it in two slots for both. Its FPGA 6522,
as measured on one card (mb-audit #9, Andrew Roughan's, April 2023; firmware
revision not recorded): the T1 interrupt and reload one cycle late (`$FE`
where a 6522 reads `$04`; AppleWin #796's A = 2), a `$0000` latch counted as
`$FFFF`, IER bit 7 reading 0, T2 reading `$00FF`, IRA (and, per AppleWin
@ d3c98bae, IRB) reading `$00`, so an AY register read gives `$00`. The
continuous period and T2's interrupt timing were never measured and follow
AppleWin, graded F. The differences are DATA of each 6522
(`Via6522::Quirks`, neutral defaults), not a branch in the timer code: every
other card runs the same arithmetic with the same results. A session saves
it as Mockingboard kind 2 with identity `02`; an older build refuses it.
Pinned by `mockingboard_megaaudio`: mb-audit's `DetectMegaAudioCard` and
its `T6522_A`/`T6522_B` MEGA Audio values against the 6522's on the A/C, the
read-backs, and a T1-interrupt handler that de-jitters from the counter (as
DIX's loader does) throwing PAGE2 exactly one beam column later — what
French Touch saw on a real Mockingboard.

**The //c Plus** seats the 4c+ the same way as the //c: Slot Config, a
session restore (`pom2::isIicExpansionConnector`, one rule now) and the SDK
(`Machine::AppleIIcPlus`) agree, and the SDK ignores the model there as it
ignores the slot — a //c's connector takes that board only, so asking for a
Sound II or a MEGA Audio on a //c no longer builds a two-VIA speech card in
it. Pinned by `mockingboard_4c_bus` (profiles) and `pom2_core_api` (//c and
//c Plus, one 6522 behind `$C400` and `$C480`).

## 2026-11-29 — The Page Monitor: a window of its own, apart from the Paint Editor

The Paint Editor's **Monitor** and **Split** boxes (1.2.7) made one window two
tools: an editor that writes video RAM and drives the soft switches so the
screen follows the canvas, and a monitor that must write neither, or it breaks
the double buffering it is there to watch. The owner split them.

- **Tools ▸ Page Monitor** (Debugging, under the Beam Inspector; palette
  `panel.pagemonitor`): the video pages live and read-only. It opens **split**
  — the page on screen beside the page not displayed (the same mode on the
  other page), the pair French Touch Dev showed — and each pane picks either
  of those or any HGR / GR / DHGR / DLGR / TEXT page, page 1 or 2. New since
  it was the editor's: it **keeps its settings** (`page_monitor_split`,
  `page_monitor_a` / `_b`, `page_monitor_zoom`, `page_monitor_colour`; a user
  who unticks Split keeps it unticked), a **zoom** (Fit, 1x-4x), and the
  **byte under the mouse in either pane** (address, main or aux, value, x / y
  in that mode's grid) — the editor's single view had it, its split had lost
  it. Nothing is drawn on the pictures. Each frame it is visible it copies
  main RAM (+ aux) under one `lockState()` and renders from the copy.
- **The Paint Editor edits, nothing else**: the Monitor and Split boxes are
  gone (`HgrPaintEditor_Monitor.cpp` deleted, the page row moved to
  `HgrPaintEditor_Layout.cpp`), and so is `setMonitorSplit` / `monitorOn` /
  `monitorSplitOn`. There is no bridge either way — no "open in the editor",
  no menu row or call passing a page from one window to the other. The two
  share only what is underneath: the page list (`hgrpaint::kVideoPages`, so
  a label or a tooltip cannot drift) and the host's render pipelines. The
  Monitor and Split boxes were never saved, so nothing is migrated.
- **French Touch Dev** docks the Page Monitor, split, where the Paint Editor
  sat as a monitor; the Paint Editor gets a side-group home in every layout.
- **The name is one string**: the `PanelCatalog.h` row's title. The window is
  `<title>###PageMonitor` and the layouts dock it as `PageMonitor`, so a
  rename keeps the docked place.
- Rules in `hgrpaint/PageMonitor.h` (portable, header-only): the page list,
  `PaneChoice` / `followPane`, the defaults, the settings form with its
  fallbacks. Pinned by the new `page_monitor_policy` (defaults, the page not
  displayed for TEXT and under 80STORE, a picked page that stays put, every
  pane round-tripping, a page the host cannot draw falling back);
  `paint_ui_probe` now draws the Page Monitor at every size and scale it
  walks (`monitor_*`: one pane, split, hovered, 2x).

## 2026-11-29 — Cross-development from the command line: restore, overwrite, jump — held

Asked by Grouik (French Touch), who assembles with ACME from an IDE: on a
megademo, save a session once the parts before the one being written have
loaded, then after each assembly restore it, drop the new part over it and
run it — `POM2 --session-load part4.pom2session --mount s6d1:megademo.dsk --load 6000:part5.bin --run 6000`.
The flags existed; the gesture was not safe.

- **The machine ran between the three actions.** Each took the state lock
  on its own and the CPU worker took it in between: the restored code kept
  running until `--load` landed, and the half-overwritten code at the old PC
  until `--run`. Measured with `--cpu-max` on a //e: hundreds of iterations
  of the restored loop, 3 runs out of 3, one capture with the old code still
  running after the restore (0 out of 5 at normal speed: a narrow window,
  which disk turbo widens whenever a drive spins). Now `MachineHold` (`ProgramLoad.h`) parks the worker from
  the first `--session-load` / `--snapshot-load` / `--load` to the `--run`
  or `--step` after it, and gives a running machine back on any other end,
  failure included. Pinned in `cli_runner`: a second session saved inside
  the held sequence equals the first to the instruction.
- **Startup mounts raced the actions.** With no positional disk the actions
  were released at 250 ms while `--mount`, `--blank-disk` and
  `--prodos-folder` ran at frame 30 — after a `--session-load` at 60 Hz,
  before it at 144 Hz. They now gate the actions like a positional disk.
- **`--load PATH`** takes the address from the name's `#06AAAA` tag
  (`HostFileTag.h`, the CiderPress convention `pom2_dos33 get` already
  writes): ACME's `!to "PART5#066000", plain` loads at `$6000`. `C:\…` is a
  path, not `$000C`. The store rules moved unchanged to `ProgramLoad.cpp`.
- **`--run`** clears a WAI/STP halt (it set the PC of a CPU that then stayed
  halted) and marks the machine changed by hand.
- **`--symbols FILE`, `--source-map FILE`, `--break ADDR`**: the Debugger's
  labels and source map (ACME label file and report, cc65 `.dbg`, …) loaded
  before the first frame, and a breakpoint as an ordered action that also
  opens the Debugger — `--break 6000 --run 6000` stops on the part's first
  instruction.
- **`POST /program/load`** — the same gesture for a POM2 already open with
  `--ai-control`: `{"session":…,"path":…,"addr":…,"run":…}`, validated and
  read before the machine is touched, held throughout
  (`AiControlServer_Program.cpp`). Pinned in `ai_control_server_smoke`.
- **`--mount` after `--session-load` swaps the disk into the restored
  drive.** A session embeds its disks and never reopens a file, so a part
  that read the disk after the restore read it as it was at save time, not
  the image just rebuilt. Written after the `--session-load`, `--mount
  sNdM:path` is now an ordered action — restore, swap, load, run, held — and
  a floppy swap: head, motor, phases and sequencer stay the session's, the
  medium and its write-protect are the new file's. `SessionLoadQueue` became
  the UI owner's generic queue (a task posted, run on the owner, the caller
  blocking) so the swap goes through the drive rack's own mount
  (`MainWindow::mountIntoDrive`, StorageCoordinator: two-phase read, notch,
  write policy) for every drive kind it serves; with no UI owner,
  `mountSessionDrive` swaps a Disk II in two phases. The detached copy it
  replaces is dropped unwritten — every eject path returns early on a
  session medium. `POST /program/load` takes the same as `"mount":
  {"slot","drive","path"}` (the `/disk` shape). Pinned in `cli_runner` by
  the guest: a program counting `$96` nibbles under the head finds the
  session disk's zero sectors, and not the rebuilt disk's, once swapped; and
  in `cli_kiosk`, `session_machine`, `ai_control_server_smoke`. A `--mount`
  before the `--session-load` keeps its old meaning.
- **A session records its disks' source paths; `--session-reopen-disks`
  puts them back.** The shortest loop is now `POM2 --session-load
  part4.pom2session --session-reopen-disks --load PART5#066000 --run 6000`.
  The path is the optional `HOSTPATH` section of the session's core
  (`SessionMedia.h`): an older POM2 skips it and loads the session as
  before, the disks still embedded; a malformed one refuses the session
  before any path reaches a file call. Recorded by default by the saves a
  person makes, with a way out at each — `--session-save-no-paths`, the File
  menu's *Record disk paths in saved sessions*, `"omit_paths":true` — since
  an absolute path discloses a user name and a folder tree; never by browser
  checkpoints, input recordings or tests. Reopening is on request only
  (`--session-reopen-disks`, `"reopen_disks":true` on `/session/load` and
  `/program/load`, a File-menu tick): each file swapped back like a
  `--mount`, held; a missing, foreign or wrong-kind file leaves the
  embedded copy and is named in the log, the status line and the HTTP reply;
  an explicit `--mount` wins. A reopened disk is an ordinary mount — writes
  reach the file under the normal policy — and its external-change baseline
  is the file as read then, so a rebuilt image is never "diverted" (pinned).
- **The //c Plus's 3.5" drives**: `--35-disk1/2/3` after a `--session-load`
  are ordered swaps too (`mount35`, the disk-change line pulsed as by a GUI
  swap). The //c's built-in Disk II and slot-5 SmartPort swap through the
  same path (`session_iic`, on all three //c profiles); a plain //c refuses
  the on-board Sony by name.
- **A swap during a block transfer fails that transfer.** A session restored
  mid-READ, then the drive swapped, used to finish the block from the NEW
  disk on the HDV card (cursor reset to block 0) and would have spliced it on
  the SmartPort card after a restore (its read cache is not saved). Now the
  rest of the block reads `$FF`, a streaming write goes nowhere, and the
  card's error is raised (SmartPort `$C0n4` bit 0, HDV status bit 5, CFFA
  ERR+ABRT) — `MountableMediaCard::failInterruptedTransfer`, pinned in
  `session_machine`.
- **The debugger's working state travels with a session.** Every breakpoint
  (BP, BPMR, BPMW) with its bank qualifier, condition and gate, the
  watchpoints, the Watch list, the cycle mark and the symbol / source-map
  PATHS: the optional `DEBUGGER` core section (`SessionDebugger.h`), skipped
  by an older POM2, refused whole when malformed, written only when the
  debugger holds something (an untouched one's session is byte-identical).
  Why paths and not tables: the assembler rewrites them at every build, so
  they are re-read at the restore, under the disk-path privacy option; a
  `--symbols` / `--source-map` file is never replaced. Why the pass counter
  of a gate restarts at zero: it counted a timeline the session leaves. The
  rule that never destroys work: the session's state replaces the debugger's
  only when asked (`--session-replace-debugger`, a tick, `"debugger":
  "replace"`) or when it holds nothing; otherwise it is kept and the load
  says so (status line, log, HTTP `"notes"`). `--session-keep-debugger` /
  `"keep"` never touch it. Browser checkpoints carry it; `.pom2rec`
  recordings do not (byte-stable). Pinned in `session_machine` (every bank
  kind, condition, gate; auto / keep / replace; malformed; old reader;
  byte-identical when empty), `cli_kiosk`, `ai_control_server_smoke`.
- **Quick save / quick load.** Ctrl+Alt+Shift+1…9 saves slot N, Ctrl+Alt+1…9
  loads it, Ctrl+Alt+Shift+0 saves to a new file named by the time,
  Ctrl+Alt+0 undoes the last load (again: redoes). File ▸ Quick save / load,
  palette `session.quicksave.N` / `session.quickload.N` /
  `session.quicksave.new` / `session.undoload`, and the Debugger's *Save
  state here* while stopped. Why this chord family: every F key already has a
  meaning (and Linux's Ctrl+Alt+F1…F7 switch consoles), laptops reach F keys
  through Fn, Ctrl+digit is the Apple's own (Ctrl+2 = NUL, Ctrl+6 = RS), and
  Ctrl+Alt+digit is unbound by default on Windows, macOS and the GNOME / KDE
  / Xfce desktops. Never Windows AltGr (AltGr+3 is `#` on AZERTY), never
  while a text field is being typed in (`KeyChord.h` `quickSlotChord`,
  pinned in `key_chord_policy`). Slots are ordinary sessions beside the one
  last loaded by name (`part4-slot1.pom2session`), else in
  `<user data>/quicksaves/`. The undo is a hidden session, because a session
  load clears the rewind ring. Pinned in `session_machine`.
- **Windows paths, tested where Windows runs.** `session_machine` (a test the
  Windows CI job runs) now parses `--load C:\dev\demo\PART5#066000`,
  `6000:C:\dev\part5.bin`, lower-case drives, UNC, `..\`, `C0\x.bin`,
  `BEEF:file`, `C:x` (an address: `$000C`), accented names and spaces, the
  Windows-shaped `--mount`, `--35-diskN`, `--symbols`, `--source-map` and
  `--session-save-no-paths`; tells a recorded path of the other OS from its
  text and never opens it; reads a real file named `Jérôme ü #066000`; runs
  the AI path fence against `..\`, mixed separators, another drive, UNC and
  `\\?\` spellings (and, on Windows, a different letter case); and checks that
  an atomic replace of a file another process holds open either lands or
  leaves the old file whole with no temporary behind. Session saves now name
  their file through `u8path`.

## 2026-11-29 — View ▸ Layout: Previous layout, and layouts of your own

Asked by Grouik (French Touch), who works on a laptop's small screen and
docks his panels by hand: trying French Touch Dev threw his arrangement
away, and nothing brought it back. A preset rebuilds the dock tree and opens
and closes panels; it was a one-way door.

- **Previous layout.** Every layout chosen from View ▸ Layout or the palette
  first keeps the arrangement on screen — the dock tree, the open panels,
  the Monitor II frame and the window size, which presets change — and
  View ▸ Layout ▸ Previous layout puts it back. It is itself undoable: the
  replaced arrangement is kept in turn, so the item flips between two. The
  kept one is a file (`_previous.pom2layout`), so it survives a quit.
- **Your layouts.** Save current layout as… names the arrangement; it joins
  the menu under the presets and the command palette (`layout.user.<name>`),
  and Manage your layouts updates, renames or deletes each. One file per
  layout in `layouts/` beside state.cfg — not in state.cfg, which is a flat
  key=value file and an ImGui layout is several KB of text — written
  atomically; in the browser, the IDBFS folder, so they persist there too. A
  session launched with `--kiosk` can apply them but not save.
- **Loaded between two frames.** ImGui's half of a layout is loaded in
  `MainWindow::beforeNewFrame()`, called by `main.cpp` after a frame is
  swapped and before `NewFrame` — where ImGui rebuilds its own docks — and
  never mid-frame.
- **A stale DockId would have crashed it.** Loading settings over live
  windows rebinds each to its saved dock node, with an assert that the node
  exists — compiled out in a release build, which then dereferences null. A
  kept layout is older than the windows (a panel closed when it was taken
  keeps the id of a node gone since, and a preset may have opened it), so
  the text is filtered first: a window whose node is not in the layout
  floats instead. Pinned by `user_layouts`, with the names, file names (no
  path separator, accents folded, no Windows device names), the format, the
  undo swap and the store.

## 2026-11-29 — AY Keyboard: four clocks, the Mockingboard first; every tune rescaled from its own; LHA-packed YM files open

Asked by Grouik (French Touch): a third clock, the Atari ST's 2 MHz, and
the rescale must go from what the OPENED FILE was written for to the clock
chosen — a YM is usually 2 MHz, a PT3 a Spectrum's.

- **Four targets: Mockingboard (the default), Atari ST, Spectrum, As
  written.** The tool's purpose, as the owner put it: load a tune written
  for a Spectrum or an Atari ST and hear what it gives on an Apple II's
  Mockingboard, to judge whether it is worth taking — so the Mockingboard
  comes first and is where a fresh start and a newly opened tune play (the
  choice is kept for the session, not saved). "As written" runs the chips
  at the tune's own clock, whatever it is — a 1 MHz Amstrad CPC YM, an
  unknown header value — byte for byte: the reference to compare the
  conversion with; greyed out until a tune is loaded (the piano then has
  the Mockingboard's clock). No Pentagon choice: 23 cents is not worth a
  control. Before, the first button ran the chips at the tune's own clock
  (labelled "Spectrum" for a PT3, "As written" for a VGM or YM) and only
  "Mockingboard" rescaled; a YM could not be heard on a Spectrum's clock,
  nor a PT3 on an Atari's. Now the chips run at the chosen target and the
  tune is rescaled from its source to it, in every combination; when the
  two are equal the registers pass through byte for byte (before, the
  rescale path rewrote R1/R3/R5/R6 even then, dropping the bits a period
  does not use).
- **The source clock is shown, with where it came from.** Under the title:
  "Written for 2.0000 MHz, Atari ST — stated by the file: YM5 header,
  offset 22", or "— by convention: no clock in a PT3..." — and "Played at
  ... : periods × 0.5114, rounded" or "its own clock". Each target's
  tooltip says what it would do to the tune loaded. The loaders already
  read the YM5/YM6 header clock (offset 22) and the VGM's (`$74`, halved by
  the YM2149's pin 26); a YM2/YM3/YM3b is 2 MHz by convention only (an
  Amstrad CPC rip in YM3 wants 1 MHz, and the file cannot say), a PT3 a
  Spectrum by convention ([F], Vortex Tracker's own default is a
  Pentagon's 1.75 MHz).
- **Rescale rules in one place** (`AyKeysVoice.h` `rescaleRegisters`):
  tone 12-bit, noise 5-bit, envelope 16-bit, rounded, never below 1, clamped
  at the top (which a FASTER target now reaches: a Mockingboard tune on
  2 MHz is × 1.96); 0 stays 0, for the target chip's own rule. Pinned by
  `ay_keys`: each source clock read from a hand-built YM5, YM3, YM3b, VGM
  and PT3; A4 on 5 × 5 clocks within one period step; identity bit-exact;
  the clamps; the piano in tune on every target; the default target; "As
  written" byte for byte on a 1.234567 MHz tune; the piano with no tune.
- **LHA-packed YM files open** — nearly all of them are ("for AY Emulator
  any YM file is LHA archive", Ay_Emul's help). POM2's own decoder
  (`LhaArchive.h/.cpp`), written from Okumura's ar002 (the -lh5- coder) and
  Yoshizaki's header table, lhasa read for three details: -lh5- and -lh0-,
  header levels 0-2, header checksum and CRC-16 verified, anything else
  refused by name, 8 MiB cap checked before allocating. The origin line
  says "LHA-packed (lh5)". Checked against lhasa 0.6.0 on 5 126 real YM
  files: 5 053 byte-identical, 0 different, the 73 others raw YM5 (read
  directly), damaged headers or truncated; 648 288 truncations and 59 600
  bit flips under ASan / UBSan, no fault, every truncation refused, 2 flips
  through a matching CRC-16 (its 1-in-65 536). The test carries its own
  tiny -lh5- encoder for its fixtures, whose output lhasa also extracts.

## 2026-11-29 — The Uthernet I reports its link; a session load silences MIDI

- **LineST on the CS8900A follows the cable.** The register read its reset
  value whatever the backend, so LinkOK was 0 for ever — a program that
  tests the link before sending saw a dead one. It is now derived at each
  read ([B] DS271PP4 § 4.4.17, re-read from a mirror: Cirrus no longer
  serves the file): a backend that moves frames gives LinkOK, 10BT and
  PolarityOK (`$1294`), no backend or "none" gives the reset value
  (`$0014`), AUIonly reports the AUI. [F] the delays (link pulses, the 50 ms
  time-out), CRS, and LinkOK on the AUI port. A card restored from a session
  therefore reads "link failed" until the host attaches a backend: the
  cable out, then back in. Pinned in `uthernet_cs8900_smoke`.
- **Loading a session sends all-notes-off** to the host MIDI port and drops
  what the Passport card had sent and the port had not played: a held note
  no longer hangs, and a SysEx or a running status cut by the load is not
  completed with bytes of another moment (`MidiOutputCoordinator::silence`).

## 2026-11-29 — A lighter Debugger: two state rows, one strip under the listing

- **More code on screen** (Grouik: "the more code is visible, the better" —
  he works on a laptop). The five rows above the listing (CPU, Video,
  Memory, Beam, Cycles) are TWO by default: PC A X Y SP, the flags, the
  beam's V and H, the cycles since the mark with its Reset; then the video
  switches, always in sight. Hovering the first row
  shows everything the five rows showed; "more" brings them back and "less"
  folds them (setting `debugger_header_detailed`).
- **One row under the listing instead of two**: the breakpoint list is the
  first tab of the tool strip ("Breakpoints (n)") instead of a header of its
  own, and it takes the height of what it lists, up to its old 200 px —
  three breakpoints no longer hold eleven lines of listing.
- **No separator lines**: the listing's frame is the boundary.

## 2026-11-29 — French Touch's original logo in the credits

- **The logo that opens Help ▸ Thank you is now the group's original one** —
  the one the French Touch adventure started with — sent by Grouik for this
  use, in place of the 280x64 hi-res logo taken from the DIX repository.
  `pic/french_touch_logo.png` is his file less a one-pixel black edge at the
  top and left: 560x150 dots, each stored as 2x4 texels (1120x600, 1-bit).
- **Drawn 560 points wide**, one point by two a dot, so every dot lands on
  whole screen pixels at 1x and at 2x. The texture filters NEAREST when
  enlarged and LINEAR when reduced: at 1x the picture is reduced 2:1, and
  NEAREST sampled exactly on the seam between two texels; averaging the two
  texels of one dot is exact. A window narrower than the logo shrinks it.
- **Layouts remember the Page Monitor's split.** French Touch Dev turns the
  split on, so Previous layout puts the user's own choice back.
- **One unit measured, not one model** (`docs/backlog/display.md`): the PAL
  decoder's constants are fitted to one monitor as it is today; its owner
  warns that another set of the same model may behave differently, so no
  preset is named after the model.

## 2026-11-22 — Archive cache writes check close failures and retain publish errors

`MediaSource` checked the extraction stream's write but not its close. A
late buffered-write error could publish a truncated image and report success;
the next mount then reused the damaged cached copy. Close is checked before
publishing, and failed writes leave no cache entry. Publishing failures in
both extraction and download now retain the actual error before temporary
cleanup, which previously replaced it with "Success". `media_source` pins
the publish error with a blocking directory on every platform, and on POSIX
uses a file-size limit to force the buffered-write failure and verify a
complete extraction on retry. Both regressions failed against the old code.

## 2026-11-22 — WAV recovery never overwrites an earlier take

A failed WAV save keeps the take beside its temporary file. The recovery
name search stopped at `.kept-1000.wav`, where POSIX rename could overwrite
an earlier recording; checking existence before rename also raced with
another instance. Recovery now publishes exclusively and retries occupied
names without that cap. `ay_music_export` fills the first 1000 recovery
names, forces a save failure, and checks every earlier take and the new WAV.
The regression fails against the previous writer.

Entries older than 1.3.0 (v1.2.7 and earlier) are in [docs/archive/CHANGELOG-pre-1.3.0.md](docs/archive/CHANGELOG-pre-1.3.0.md).

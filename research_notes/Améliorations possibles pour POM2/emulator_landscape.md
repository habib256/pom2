# Apple II emulator feature landscape 2024-2026, and what POM2 lacks

Researched 2026-11-18. POM2 baseline read from `CLAUDE.md`, `README.md` § What's inside,
`TODO.md`, `docs/decisions/project-scope.md`, `docs/backlog/*.md` (incl. `possibilities.md`,
`parked.md`) plus keyword greps of `DEV.md` / `docs/USER-GUIDE.md` (no source code read).
Status legend used throughout: **HAS** = already in POM2 · **BACKLOG** = in a POM2 backlog
file or `possibilities.md` · **PARKED/OUT** = frozen, parked or ruled out in the scope doc ·
**ABSENT** = not found anywhere in POM2's docs (grep-based; "absent from docs" is not a proof
of absence from code, flagged where doubtful).

## Q1 — What do the leading emulators offer that is notable (features, UX, debugger, video, cards, recording, scripting), mapped against POM2?

### Takeaway
POM2 already matches or exceeds every competitor on machine/card breadth, disk fidelity,
rewind, debugger depth and automation. The genuine gaps are almost all **host-side
conveniences and developer/creator tooling**: A/V recording (video + audio), an
Applesoft-level debugger, a memory heat map / RAM search, deterministic input recording,
a built-in MCP server (POM2 has an HTTP API meant to be wrapped by one), UI translations,
a libretro core, copy-protection dongles, browser deep links / link builder, multi-disk
archive swapping, A2R flux import, and a handful of new MAME cards.

### Cited Findings

#### AppleWin (Windows; v1.32.1.0 of 2026-10-04 is current)
- New "Slots" configuration page, any card in any slot, per-card config pages (v1.32.0.0, 2026-05-23) — [AppleWin releases](https://github.com/AppleWin/AppleWin/releases) → POM2 **HAS** (Slot Config).
- Shift-key mod in GUI + save-state; `-ssc-tcp-port`; per-socket AY variant choice `ay8910|ay8912|ay8913|ym2149`; PB0/PB1 float high on II/II+ when joystick disconnected (v1.32.1.0, 2026-10-04) — [AppleWin v1.32.1.0](https://github.com/AppleWin/AppleWin/releases/tag/v1.32.1.0) → shift mod / SSC TCP / game-port-disconnected: POM2 **HAS** (`keyboard_shift_key_mod`, SSC telnet, `game_port_connected`). Per-socket AY *chip variant selection*: **ABSENT from docs** (POM2's DEV only names AY-3-8913 for Echo+/Phasor).
- Debugger address prefixes for breakpoints/memory (slot, bank, LC bank, ROM) and Mockingboard state inspection `m1 s4/mba` (v1.31.0.0, 2025-09-28); 64-bit build — [AppleWin releases](https://github.com/AppleWin/AppleWin/releases) → POM2 **HAS** bank-qualified breakpoints (`docs/debugger-banks.md`).
- Right-click drive button: create new blank or formatted DOS/ProDOS disk; distro now bundles DOS 3.3 System Master + ProDOS 2.4.3; RamWorks III up to 16 MiB; //e with **empty aux slot or 1 KiB 80-column card** (floating bus for aux); `-alt-cpu-emu` (v1.30.21.0, 2025-05-31) — [AppleWin releases](https://github.com/AppleWin/AppleWin/releases) → new-disk: POM2 **HAS** (Disk Library New Blank, `pom2_disk`); bundled Apple OS disks: **BACKLOG** (possibilities.md, licence decision needed); RamWorks 16 MB: POM2 stops at 8 MB (minor gap); empty-aux / 1 KB-80-col //e: **ABSENT from docs**.
- **Copy-protection dongles**: Hayden's Applesoft compiler protection key (v1.30.20.0, 2024-11-16); Robocom Interface Module 1000/1500 dongle values (v1.30.18.0, 2024-03-23) — [AppleWin releases](https://github.com/AppleWin/AppleWin/releases) → **ABSENT** (no "dongle" anywhere in POM2 docs).
- HDC Format command; SmartPort HDC firmware with up to 8 units (v1.30.19.0, 2024-07-28 / v1.30.20.0) — same source → POM2 **HAS** (SmartPort 8 units, Liron 14).
- Saturn card in slot 3 for RoboCAD 2; speaker mono→stereo buffer (v1.30.18.0, 2024-03-23) — same source → POM2 **HAS** (Saturn 128K, stereo bus).
- AppleWin explicitly does not emulate //c, //c+, Laser 128 or IIgs — [AppleWin GitHub](https://github.com/AppleWin/AppleWin) (via search snippet) → POM2 is ahead (//c, //c+, //c PAL).

#### MAME apple2 drivers + `a2bus` (current card list read from `cards.cpp` on master, 2026-11-18)
- New/upgraded `a2bus` devices 2024-2026, from the commit log — [MAME a2bus commits](https://github.com/mamedev/mame/commits/master/src/devices/bus/a2bus):
  - SNES MAX (2024-03-10) → POM2 **HAS**.
  - Wico Trackball, Wico Command Control joystick adapter, 4 paddles on the Sirius JoyPort for ][/][+ (2024-08-25) → JoyPort Atari mode **HAS** (INPUT-007); **Wico Trackball ABSENT**.
  - ProDOS filesystem browsing in MAME's media UI (2024-02-10) → POM2 **HAS** host tools (`pom2_prodos`, Disk Library).
  - D13 read (2024-11-11); 140K 5.25" in .2mg r/w (2026-08-20) → `.d13` **HAS**; 140K-in-2MG not verified.
  - Apple IEEE-488 card (2025-06-21) → **PARKED/OUT** ("deliberately skipped", parked.md).
  - Videoterm primary/alternate character-set switch (2025-11-10); UltraTerm font selection (2025-11-16) → **BACKLOG** (parked.md: "the other MAME character sets … as a setting").
  - ROM cards loadable in any slot, `romcardfp/int/forth` (2025-11-08/09, 2026-10-12 Offete FORTH-79) → **ABSENT** (no ROM card / Applesoft-or-Integer-in-a-card in POM2 docs).
  - IBS AP 2 serial (2025-12-06), Apple II Serial Interface Card `sic` (2026-03-07), Micromint Sweet Talker speech (2026-03-09), Mountain Hardware Apple Clock (2026-08-25), Covox Sound Master (2026-09-02), Micromax Printmax (2026-09-04) → all **ABSENT** (period cards; none named by software in POM2's backlog).
  - Apple High-Speed SCSI "modernized and upgraded to working" (2026-08-16) → **PARKED/OUT** (CARDS-006 frozen).
  - PC Transporter "major rework to working: MS-DOS and Windows 3.0 now run" (2026-09-24) → **PARKED/OUT** (PARKED-001 "a project in itself").
  - Saturn LC banking fix by Peter Ferrie (2026-10-28) → POM2 **HAS** Saturn; worth a parity check.
- Other cards in MAME's list POM2 lacks: Mountain Computer Music System `mcms1/2`, AE Super Music Synthesizer, ALF Apple Music II, ADS Noisemaker II, Decillonix DX-1 sampler, Magic Musician, generic 6840+6850 MIDI, Echo II, SSB speech, ComputerEyes/2, Grafex (µPD7220), Synetix SuperSprite, Third Millennium Arcade Board, Q68/Q68 Plus (68000), The Mill / Excel-9 (6809), TimeMaster II H.O., RamFactor, RAMFast SCSI, Vulcan/Focus/Zip IDE, Sider SASI, Corvus, Booti, AppleIISD, ProDOS ROM Drive, SwyftCard, Vista A800 8" — [MAME cards.cpp](https://github.com/mamedev/mame/blob/master/src/devices/bus/a2bus/cards.cpp). POM2 status: MCMS, TimeMaster H.O., RamFactor, The Mill, SCSI, PC Transporter = **PARKED** (parked.md / cards.md); Passport MIDI = **PARKED** (AUDIO-009 frozen); a2sd/booti/sider/ComputerEyes/IEEE-488 = **OUT** ("deliberately skipped"); the rest **ABSENT**.
- MAME core 2024-2026: Apple IIe/IIc "DE and SE" models (2024-12-19); IIc IOUDIS/DHIRES readback polarity fix (2025-09-11); Laser 128 8048 keyboard dump (2026-08-11); new cycle-interruptible 65816 core (2026-08-23); apple2gs address-map accuracy (2026-05-18) — [MAME apple2e.cpp history](https://github.com/mamedev/mame/commits/master/src/mame/apple/apple2e.cpp), [apple2gs.cpp history](https://github.com/mamedev/mame/commits/master/src/mame/apple/apple2gs.cpp). German/Swedish //e: POM2 **ABSENT** (only US + PAL //e/ //c FR-style profiles); clones **OUT**.
- MAME host features documented: `-aviwrite`, `-mngwrite`, `-wavwrite` (A/V capture), `-record`/`-playback` (input movies), `-rewind`, `-cheat`, `-autoboot_script` (Lua), `-debugger gdbstub` — [MAME command-line reference](https://docs.mamedev.org/commandline/commandline-all.html). POM2: rewind **HAS**; **A/V recording ABSENT**, **input record/playback ABSENT**, **cheat engine ABSENT**, **in-process scripting ABSENT** (HTTP API + C++ SDK instead), **gdb remote stub ABSENT**.

#### izapple2 (Go; v2.6.0 of 2026-11-02)
- v2.6.0 (2026-11-02): //c ROMs 255/0/3/4 with IWM and SmartPort, WOZ write, SSC to console/file/TCP/**emulated modem**, Liron, SoftCard II, Applicard; tape swappable at runtime (WAV drop); `-startTime` for reproducible runs — [izapple2 v2.6.0](https://github.com/ivanizag/izapple2/releases/tag/v2.6.0) → all hardware **HAS** in POM2; emulated Hayes-style modem **not found in POM2 docs**; deterministic guest clock start (`-startTime`) **not found** (POM2's corpus is hashed/fingerprinted, but no documented "fixed RTC start" flag).
- v2.5.0 (2026-10-06): `-saveDir` **write overlays** (writes go to an overlay file keyed by the image checksum; image itself never modified); **libretro core** (RetroArch, M3U disk playlists); experimental SDL3 frontend; Offete Forth ROM card; four screen modes; F8 "drop target" screen showing drives — [izapple2 v2.5.0](https://github.com/ivanizag/izapple2/releases/tag/v2.5.0) → overlay: POM2 **partial** (writes go to the image by default; `.guest-<ts>` divert only on external change; `POM2_MEDIA_WRITE_DEFAULT=protected`); **libretro core ABSENT**; **M3U playlists ABSENT**.
- v2.3.0 (2026-07-17): cassette WAV, Mockingboard, text paste, custom machine models via env var, Apple Pascal preset, WASM frontend, Apple II **Profile Interface Card**, monitor-call tracing — [izapple2 v2.3.0](https://github.com/ivanizag/izapple2/releases/tag/v2.3.0) → POM2 **HAS** all except the ProFile interface card (**ABSENT**).
- v2.1 (2024-08-31): ProDOS ROM Drive card, Ralle Palaveev's ProDOS-Romcard3, 13-sector disks, Basis 108 clone — [izapple2 v2.1](https://github.com/ivanizag/izapple2/releases/tag/v2.1) → ROM-drive cards **ABSENT**; Basis 108 **OUT** (clones).

#### Apple2TS (TypeScript, browser + PWA; v3.7.0 of 2026-10-07; very active, IIgs work merged 2026-11-16)
- Feature set from the README: dynamic slot config; SuperSerial, SoftCard, **VERA graphics card** (with SD-card storage), **Passport MIDI** (WebMIDI in/out), VidHD, Videoterm, RamWorks to 8 MB, dual Mockingboards; WOZ 1/2 write-back, **WOZ 2.1 FLUX and A2R3 flux read-only**, `.zip/.7z/.gz` with **multi-disk auto-mount into a per-drive swapper**; **URL parameters + Link Builder** (`#disk1.woz,disk2.woz`, per-drive params, labels); built-in **AI agent** (Claude, ChatGPT, DeepSeek, Gemini, local Ollama); **Weblate translations** — [Apple2TS README](https://github.com/ct6502/apple2ts). POM2: VERA **ABSENT**; Passport MIDI **PARKED** (AUDIO-009); A2R **ABSENT** (WOZ FLUX **HAS**); 7z **ABSENT**, multi-disk swapper **ABSENT** (POM2 takes the *first* image of a zip); URL deep links/link builder for the browser build **ABSENT**; in-app LLM agent **ABSENT** (POM2 has the loopback HTTP API an external agent uses); UI translation **ABSENT** (POM2 docs are English-only by rule).
- v3.7.0 (2026-10-07): **memory heat map** view in the debugger, disassembly heat colours, **HGR magnifier**, **compare physical memory with a session snapshot**, remote-control: **bounded memory search**, memory write watchpoints, deterministic key sequences, **conditional input sequences interrupted by memory conditions**, paused session snapshots, minimal headless UI; Klaus decimal/interrupt tests in-app — [Apple2TS CHANGELOG](https://github.com/ct6502/apple2ts/blob/main/CHANGELOG.md). POM2: heat map **ABSENT**; RAM search **BACKLOG** (possibilities.md "RAM search panel"); snapshot-diff **ABSENT from docs**; watchpoints **HAS**; scripted key sequences **partial** (paste + HTTP); conditional input sequences **ABSENT**.
- v3.6.0 (2026-09-09): one-shot breakpoints, DemoZoo integration, cloud-drive disks, Total Replay HDV export — same source. Cloud drives (Google Drive/OneDrive) **ABSENT**; POM2 opens http(s)/TNFS URLs (**partial**).
- v3.5.x (2026-07/08): **MIDI IN**, ImageWriter UK paper size, **soft-switch tooltips in disassembly**, numpad keyboard joystick with diagonals, i18n 13 languages, HDV export — same source. Keyboard joystick **HAS** (INPUT-004).
- v3.3.0 (2026-04-01): **Applesoft debugger features** (issue #202), BASIC renumber, Sirius Joyport — same source. **Applesoft-level debugging ABSENT** in POM2 (POM2 lists/tokenizes BASIC but has no BASIC-line breakpoints/variable view per its docs).
- v3.1/3.1.1 (2025-11-23 / 2026-01-17): breakpoint actions, quarter-track reading, Video-7 160/560 mono/mixed modes, CRT curvature, iPhone keyboard — same source. POM2 **HAS** Video-7, quarter tracks, CRT barrel; breakpoint *actions* not verified.
- v3.0 (2025-05-07): "Apple exPectin" (expect-style automation panel) — [Apple2TS v3.0](https://github.com/ct6502/apple2ts/releases/tag/v3.0). v2.9 (2025-04-06): touch joystick, Internet Archive search panel, disk bookmarks with screenshots, zipped images — [CHANGELOG](https://github.com/ct6502/apple2ts/blob/main/CHANGELOG.md). Touch joystick **PARKED** (UI-008/WASM-002); Internet Archive browser **ABSENT**; disk thumbnails **BACKLOG** (UI-009).

#### Virtual ][ (macOS, commercial; v13.3, undated, current on 2026-11-18)
- Key features: ][/][+/ //e/ //c; Epson FX-80 + ImageWriter II to PDF; **Spotlight indexing of Apple II files inside disk images**; **Finder icons of saved snapshots show a miniature of the screen**; cassette; Z80/CP/M; debugger; **transfer real diskettes to the Mac via a serial cable**; v13.3: user-configurable hi-res colour palette, **AppleScript** vocabulary incl. a command to wait for a specific hi-res screen — [virtualii.com](https://virtualii.com/). 13.1.1 in Jan 2026 for macOS 26 per a secondary source — [tech-insider](https://tech-insider.org/applewin-vs-virtual-ii-vs-gsplus-2026/) (SEO-style page, low confidence).
- POM2: printers/cassette/CP/M **HAS**; Spotlight importer **ABSENT**; snapshot Quick-Look thumbnails **ABSENT** (UI-009 thumbnails undecided); AppleScript **ABSENT** (HTTP API is the cross-platform equivalent); real-disk transfer over serial (ADTPro-style) **ABSENT from docs** (POM2 has host serial ports for FujiNet, `SerialPort.h`).

#### microM8 (Go, Paleotronic; continuously deployed, no versioned changelog)
- Features page: OpenGL **3D voxel** modes with programmable camera; live rewind / "PVR" memory recording; **record and play back the Mockingboard stream**; **run up to seven machines at once, communicating via shared memory**; **microPAK "upcycling" packages** (colour remap, 3D pixel shift, music, backdrops, overlays, **memory cheats**, control programs); web-browser debugger; cloud disk library; Epson printer → PDF; virtual telnet "modem" for BBSes; 3D Applesoft/Logo interpreters; built-in updater — [microM8 features](https://paleotronic.com/software/microm8/features/). Built-in **MCP server** in desktop builds announced 2025-08-03 — [Paleotronic post](https://paleotronic.com/2025/08/03/connect-ai-to-microm8-apple-iie-emulator-and-turtlespaces-logo-using-mcp-model-context-protocol-for-vibe-coding-and-other-activities) (title/date from search listing; page body not fetched — TLS cert error).
- POM2: voxel **HAS** (frozen), rewind **HAS**, Epson **HAS**; Mockingboard/audio recording **ABSENT**; multiple simultaneous machines **ABSENT**; cheats/upcycling packs **ABSENT**; MCP **partial** (DEV.md: the HTTP server was "written for AI agents: `curl` or an MCP driver", inspired by microm8-cln — but no built-in MCP endpoint); update notice **BACKLOG** (possibilities.md).

#### LinApple 3.0 betas (2026-08-24 → 2026-11-12)
- beta-3 (2026-09-05): full **terminal (TUI) frontend** rendering HGR with Unicode half-blocks/Braille, works over SSH; **`--basic-sync <file>`: bidirectional live sync of an Applesoft program with a host text file/IDE**; embedded ROMs; clones (Pravets, TK3000, Base64A); paddle trim — [LinApple releases](https://github.com/linappleii/linapple/releases). beta-4 (2026-11-12): bit-level Disk II sequencer, WOZ v1/v2 write — same source.
- POM2: TUI **ABSENT**; BASIC live-sync **ABSENT** (POM2 has `pom2_dos33 put` tokenizer + Save BASIC listing, i.e. one-shot, not live); embedded Apple ROMs **OUT** by POM2's no-copyrighted-firmware rule; clones **OUT**.

#### Casso (Windows, MIT; v1.32 of 2026-10-07)
- One app = emulator + AS65/Merlin-compatible assembler + disk manager; `CassoCli` headless assemble-and-run; three hot-swappable themes incl. a **skeuomorphic modelled desk / monitor / drives that change with the machine**; daily update check with in-place self-update (v1.32) — [Casso README](https://github.com/relmer/Casso). POM2: assembler, disk tools, headless **HAS**; Casso survey already mined (possibilities.md); skeuomorphic machine-specific chrome **ABSENT** (POM2 has drive art + photo keyboard); update notice **BACKLOG**.

#### Others
- Clock Signal (CLK): monthly releases through 2026-07-23; Apple II items in 2024-2026 notes are fixes only (65C02 BBR/BBS bus behaviour 2024-08-27, joystick axis fixes 2025-10, OpenGL video fix 2026-07-20) — [CLK releases](https://github.com/TomHarte/CLK/releases). No new Apple features found.
- apple2js: 2025-2026 commits are a React migration (2026-02-11) and dependency bumps — [apple2js commits](https://github.com/whscullin/apple2js/commits/main). No new features found.
- OpenEmulator: last push 2025-07-24 — [GitHub](https://github.com/openemulator/openemulator). Dormant.
- Steve2: last push 2024-05-08, last release 2020 — [GitHub](https://github.com/trudnai/Steve2). Dormant.
- Ample (MAME front-end, macOS): tracks MAME (r82 = MAME 0.289, 2026-08-01); r79 (2026-03-07) added experimental **A2retroNET** (SSC + 8 ProDOS/SmartPort images) — [Ample releases](https://github.com/ksherlock/ample/releases). POM2 already followed A2retroNET's shape for 8 SmartPort units (scope doc).
- GSSquared (Jawaid Bazyar): v0.8.0 (2026-05-20, IIgs 3.5"), v0.9.0 (2026-07-10): ][ to IIgs ROM 01, **//e Enhanced with 65816 + SHR**, **custom machine profiles as `.gs2` TOML files editable in-app and openable from Finder**, A2Fusion settings import, GPU CRT shader, **SecondSight VGA** — [Call-A.P.P.L.E., v0.9.0](https://www.callapple.org/?p=82896); [Call-A.P.P.L.E. 2026-05-20](https://www.callapple.org/2026/05/20/). POM2: user-named custom machine profile files **ABSENT from docs** (POM2 has 9 fixed profiles + per-slot settings); SecondSight **PARKED** (CARDS-007).

#### POM2 strengths competitors do not show (for balance)
- Le Chat Mauve RGB family, PAL //c, CP/M on five Z80 cards, Porte Parole/MEA8000, E-Z Color TMS9918, Workstation Card, Liron LLE, built-in NAT, OS-call trace incl. CP/M BDOS, resumable v7 sessions, durable atomic write-back policy, compatibility corpus with hashes — POM2 `CLAUDE.md`/`README.md` (local). None of the surveyed release notes lists comparable PAL/Chat Mauve or write-integrity work.

### Inferences
- **Highest-value genuinely absent features** (no POM2 backlog entry, no scope ruling against them), ranked by breadth of use and by how often competitors ship them:
  1. **A/V recording** — video (GIF/MP4/AVI) + WAV/Mockingboard-stream capture. MAME, microM8 have it; POM2 has screenshots/PNG only. Fits POM2's `emuCycles` audio bus (record cycle-stamped, not wall-clock). Useful for demos (DIX), bug reports and the scene.
  2. **Applesoft-level debugger** (BASIC line breakpoints, current line, variable/array view, step by statement) — Apple2TS 3.3.0; POM2 already decodes Applesoft (`ApplesoftListing`, tokenizer), so the parsing half exists.
  3. **Memory heat map + RAM search + snapshot diff** — Apple2TS 3.6/3.7; RAM search is already in possibilities.md; heat map and diff are not.
  4. **Deterministic input recording/playback (input movies)** — MAME `-record/-playback`; complements POM2's rewind/corpus and would make bug reproductions shareable.
  5. **Built-in MCP endpoint** — microM8 (2025-08) and Apple2TS ship one; POM2's HTTP API is 90 % of the work.
  6. **Multi-disk archives/M3U swap lists** and **A2R3 flux import** — Apple2TS, izapple2; POM2 takes only a zip's first image.
  7. **Copy-protection dongles** on the game port (Hayden, Robocom; AppleWin) — small, software-named, fits POM2's "named software" rule.
  8. **Browser deep links** (`?disk=…&machine=…`) for the WASM build — Apple2TS's most distinctive web-UX feature; low cost.
  9. **libretro core** — izapple2 2.5.0; reaches RetroArch/handheld users.
  10. Smaller: per-socket AY variant (AppleWin), //e with empty aux / 1 KB 80-col card (AppleWin), RamWorks 16 MB, German/Swedish //e (MAME), ProDOS ROM-drive / ROM cards (izapple2, MAME), Videoterm/UltraTerm alternate char sets (already in parked.md), Wico trackball, user-editable HGR palette (Virtual ][ 13.3), Spotlight/Quick-Look integration (Virtual ][), LinApple-style BASIC live-sync with a host editor, terminal frontend.
- Card gaps (MCMS, TimeMaster H.O., RamFactor, SCSI, PC Transporter, Passport MIDI, The Mill) are already **parked by POM2's scope ruling** ("a card leaves Parked only when a named piece of software needs it"); MAME making HS-SCSI and PC Transporter "working" in 2026 gives those an oracle, which parked.md names as the porting criterion.
- VERA (Apple2TS) is a modern homebrew card with a growing catalogue of ports (Time Pilot, H.E.R.O. "Mine Rescue", Freegemas listed in Apple2TS's "new releases"), i.e. it could meet POM2's named-software bar; not in any POM2 doc.

### Gaps
- Virtual ][ release dates for 12.x-13.3 could not be verified (virtualii.com version-history URL 404; the home page shows no dates).
- microM8 MCP post body and any 2024-2026 microM8 changelog could not be fetched (TLS certificate failure; no versioned release notes exist).
- KEGS 2024-2026 release notes not reached (sheppyware URL 404); only that 1.38 existed by 2026-01-20 (MorphOS port listing, via search) and GSplus v1.38.0 (2026-07-19) is based on KEGS — [GSplus releases](https://github.com/digarok/gsplus/releases).
- "Crossrunner" (IIgs) not found in any search; no information.
- Several "ABSENT" calls rest on doc greps only (AY variant choice, breakpoint actions, snapshot diff, Hayes modem, fixed-RTC start, empty aux slot); confirm in code before acting.
- AppleWin dongles predating 2024 (e.g. SDS/Cortechs) are recalled, not verified here.

## Q2 — What did each emulator ship recently (2024-2026), and which new cards/peripherals reached AppleWin and MAME?

### Takeaway
2026 was unusually busy: AppleWin rebuilt its configuration GUI (1.32, 2026-05) and added an AY-variant/socket model; MAME added ~9 period cards and made HS-SCSI and PC Transporter work; izapple2 went from 2.2 to 2.6 in four months (//c, libretro, overlays); Apple2TS shipped v3.1→v3.7 plus a IIgs target; LinApple 3.0 betas added a TUI and BASIC live-sync; GSSquared emerged as a new ][-to-IIgs emulator.

### Cited Findings
- AppleWin release cadence: 1.30.18 (2024-03-23), 1.30.19 (2024-07-28), 1.30.20 (2024-11-16), 1.30.21 (2025-05-31), 1.31.0.0 (2025-09-28), betas 1.31.0.2-.4 (2026-03/04), 1.32.0.0 (2026-05-23), 1.32.1.0 (2026-10-04) — [AppleWin releases](https://github.com/AppleWin/AppleWin/releases).
- AppleWin new peripherals/capabilities 2024-2026: SmartPort HDC firmware (8 units), SSI263 improvements + SSI263AP default, Saturn in slot 3 / configurable 16K-128K, Hayden and Robocom dongles, RamWorks 16 MiB, empty-aux / 1 KiB 80-col //e, 13-sector Disk II firmware option, SC01 add/remove, AY socket variants (ay8910/8912/8913/ym2149), No-Slot Clock checkbox — same source.
- MAME new a2bus devices 2024-2026 (date = commit): SNES MAX 2024-03-10; Wico Trackball/Command Control + JoyPort paddles 2024-08-25; IEEE-488 2025-06-21; ROM cards any slot 2025-11-09; IBS AP 2 serial 2025-12-06; Apple II Serial Interface Card 2026-03-07; Sweet Talker 2026-03-09; Mountain Hardware Apple Clock 2026-08-25; Covox Sound Master 2026-09-02; Printmax 2026-09-04; FORTH-79 ROM card 2026-10-12; HS-SCSI → working 2026-08-16; PC Transporter → working 2026-09-24 (also on apple2gs 2026-09-29); AppleCD SC external 2026-01-06 — [MAME a2bus commits](https://github.com/mamedev/mame/commits/master/src/devices/bus/a2bus).
- izapple2: 2.0 (2024-02-14), 2.1 (2024-08-31), 2.2 (2025-01-26: SoftCard Z80/CP/M, BDOS + CP/M-65 traces, UltraTerm), 2.3.0 (2026-07-17), 2.4.0 (2026-08-04: Homebrew), 2.5.0 (2026-10-06), 2.6.0 (2026-11-02) — [izapple2 releases](https://github.com/ivanizag/izapple2/releases).
- Apple2TS: v2.7 (2025-01-19), v2.9 (2025-04-06), v3.0 (2025-05-07), v3.1 (2025-11-23), v3.2.0 (2026-02-17: II+ mode), v3.3.0 (2026-04-01), v3.5.0 (2026-07-14), v3.5.2 (2026-08-06), v3.6.0 (2026-09-09), v3.7.0 (2026-10-07); on 2026-11-15/16: WOZ 2.1 FLUX + A2R3 playback, IIgs runtime foundation, cross-target profiles — [CHANGELOG](https://github.com/ct6502/apple2ts/blob/main/CHANGELOG.md); [commits](https://github.com/ct6502/apple2ts/commits/main).
- LinApple v3.0-beta-2 (2026-08-24), beta-3 (2026-09-05), beta-4 (2026-11-12) — [LinApple releases](https://github.com/linappleii/linapple/releases).
- Casso v1.29-v1.32 (2026-09-30 → 2026-10-07) — [Casso releases](https://github.com/relmer/Casso/releases).
- Ample r79-r82 (2026-03-07 → 2026-08-01), tracking MAME 0.286-0.289; MAME moved SDL2→SDL3 at 0.286 — [Ample releases](https://github.com/ksherlock/ample/releases).
- GSplus v1.38.0 (2026-07-19: CRT glow fix, 8-bit modes centred in SHR frame) — [GSplus releases](https://github.com/digarok/gsplus/releases).
- GSSquared 0.7.0 (2026-02-03, per [vitno.org](https://vitno.org/2026/02/03/gssquared-emulator-version-0-7-0-released/), title only), 0.8.0 (2026-05-20), 0.9.0 (2026-07-10) — [Call-A.P.P.L.E.](https://www.callapple.org/?p=82896).

### Inferences
- POM2 has independently landed most of what AppleWin and izapple2 shipped in 2024-2026 (SmartPort 8 units, Saturn, //c, Liron, SoftCard II, Applicard, UltraTerm, SNES MAX, JoyPort, keyboard joystick, slot GUI), often earlier or deeper.
- The 2026 MAME card wave is mostly period peripherals with little software demand; under POM2's scope ruling they stay out unless named software appears. The two that change category are HS-SCSI and PC Transporter, which now have a working MAME oracle.
- The fastest-moving competitor in *features users touch* is Apple2TS (debugger visualisations, automation, browser UX, AI agent, i18n). It is POM2's closest comparison for the WASM build.

### Gaps
- MAME `whatsnew` per release (0.263-0.290) was not read in full; card dates come from commit dates, not release numbers.
- AppleWin's GitHub master after 1.32.1.0 (unreleased work) not inspected.

## Q3 — Which features do users praise most?

### Takeaway
Little direct 2024-2026 forum evidence was retrievable; what exists points to microM8's breadth/visual modes, AppleWin as the Windows default, Apple2TS's zero-install browser experience (KansasFest talks), and KEGS for IIgs. Treat as weak evidence.

### Cited Findings
- A guide names microM8 the author's favourite cross-platform Apple II emulator — [howtoretro](https://www.howtoretro.com/emulation/apple-ii-emulators/) (via search snippet; undated).
- A 2026 comparison calls AppleWin the default recommendation for Windows — [tech-insider](https://tech-insider.org/applewin-vs-virtual-ii-vs-gsplus-2026/) (SEO-style source, low confidence).
- An AppleFritter poster calls KEGS their go-to and praises host copy/paste via PR#1/IN#1 — [AppleFritter](https://www.applefritter.com/node/39489) (via search snippet).
- Internet Archive runs Apple II software through MAME's `apple2ee` — [Software Preservation Network thread](https://groups.google.com/g/software-preservation-network/c/AIWz7Nvq_9s) (via search snippet).
- Apple2TS presented at KansasFest 2024 ("Latest Developments in Browser-Based Apple IIe Emulation") and announced a KansasFest 2025 talk covering Mockingboard, MIDI, ImageWriter II printing and the 6502 debugger — [Class Central KFest 2024 video](https://classcentral.com/classroom/youtube-apple2ts-lights-sound-action-chris-torrence-kansasfest-a24evr-2024-348319); [KansasFest schedule PDF](https://kansasfest.org/schedule/pdf) (undated, may be 2024).
- microM8 was used by the Nox Archaist developer for debugging (2019) — [Paleotronic tag page](https://paleotronic.com/tag/emulation/).
- Apple2TS community contributions are visibly debugger/UX-driven (heat map, HGR magnifier, tooltips, small-window layout fixes) — [CHANGELOG](https://github.com/ct6502/apple2ts/blob/main/CHANGELOG.md).

### Inferences
- Users value (a) instant start with no ROM hunting (Apple2TS, LinApple's embedded ROMs, AppleWin's bundled disks), (b) visual debugging aids, and (c) one-click sharing (URLs). POM2's no-copyrighted-firmware policy is a deliberate handicap on (a); its first-launch ROM download offer is the mitigation.

### Gaps
- r/apple2 and comp.sys.apple2 threads from 2024-2026 were not surfaced by search; no reliable quantitative popularity data (downloads, stars aside: apple2js 519, LinApple 184, Ample 128, OpenEmulator 112, Apple2TS 110, Steve2 76, GSplus 18, Casso 12 — GitHub API, 2026-11-18).

## Q4 — Apple IIgs: who emulates it, how much demand, and what is POM2's scope position?

### Takeaway
IIgs emulation is active and crowded in 2026 (MAME, KEGS/GSplus, GSSquared, Clock Signal, Apple2TS's new IIgs target, microM8 claims IIgs). POM2's scope document puts IIgs explicitly **out of scope**, delegated to a separate `pom2gs` project.

### Cited Findings
- POM2 scope: "**Apple IIgs / ProDOS 16** — lives in the separate **pom2gs** project (Mega II + FPI + GLU + Ensoniq DOC); never in POM2." — `docs/decisions/project-scope.md` § Out of scope (local). POM2 offers IIgs-adjacent pieces only: VidHD SHR on a //e, the SCC chip, MOOF/3.5" media (`CLAUDE.md`, local).
- MAME apple2gs got an accurate address map (2026-05-18), a new cycle-interruptible 65816 core (2026-08-23), PC Transporter support (2026-09-29) — [MAME apple2gs.cpp history](https://github.com/mamedev/mame/commits/master/src/mame/apple/apple2gs.cpp).
- GSplus (KEGS-based, SDL3) v1.38.0 released 2026-07-19 — [GSplus releases](https://github.com/digarok/gsplus/releases).
- GSSquared 0.9.0 (2026-07-10) runs IIgs ROM 01 and a "//e Enhanced with 65816 CPU and Super Hires" — [Call-A.P.P.L.E.](https://www.callapple.org/?p=82896).
- Apple2TS merged "restore the Apple IIgs runtime foundation" on 2026-11-16, with a separate IIgs deployment (apple2gts.com) and classic-vs-GS profiles — [Apple2TS commits](https://github.com/ct6502/apple2ts/commits/main); [README](https://github.com/ct6502/apple2ts).
- microM8's site title lists "Apple II / IIe / IIgs / III Emulator" — [microM8 features](https://paleotronic.com/software/microm8/features/) (the feature list itself only describes II+/IIe; IIgs depth unverified).
- Casso lists IIgs as "on the horizon" — [Casso README](https://github.com/relmer/Casso).
- Clemens IIgs shows no 2025-2026 activity found — [clemens_iigs](https://www.github.com/samkusin/clemens_iigs) (via search).

### Inferences
- Demand is real (four active IIgs projects plus a new web one), but it is well served; adding IIgs to POM2 would contradict a written scope decision and the `pom2gs` split. The overlap worth watching is the "//e + 65816 + SHR" hybrid (GSSquared) versus POM2's VidHD, which already gives SHR on a //e.

### Gaps
- No quantitative IIgs demand data (download counts, survey) found.
- KEGS's own 2024-2026 release notes not reached; Crossrunner not found.

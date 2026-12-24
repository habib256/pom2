# Backlog — Possibilities

[Planning index](../../TODO.md) · [Scope decisions](../decisions/project-scope.md)

Moved out of `TODO.md` on 2026-11-17 so that the index holds only the action
queue. **Nothing on this page is a task**: no ID, no domain entry, no
acceptance criterion, nothing scheduled. Taking one means giving it an ID in
its domain file first.

<a id="casso-possibilities"></a>

## Possibilities — what is left of the Casso survey

Recorded 2026-11-06. Casso (MIT, read at `2d899adf`) is another Apple II
emulator — grade **D** evidence like any other, and for most of this list
not evidence at all: these are host-side conveniences and test methods, not
claims about the machine. What POM2 already took from the survey is in
[CHANGELOG.md](../../CHANGELOG.md) (the built-in NAT, the per-monitor CRT presets,
the SSI263 formant voice, the audio items, the write-integrity policy, the
disk tools).

**None of these is a task.** They have no ID, no domain entry and no
acceptance criterion, and nothing here is scheduled. Taking one means giving
it an ID in its domain file first, and re-reading Casso at a named revision
if the *design* is what is being borrowed. Sizes are estimates made while
reading, not measurements.

### Sound

| Possibility | Size | Note |
|---|---|---|
| Cassette: a more tolerant decoder, AIFF input, automatic speed-up while the tape runs, audio that stays in step under turbo | medium | Four separable pieces; the decoder is the one a real tape recording would exercise. |
| Per-drive pan for the floppy sounds (drive 1 left, drive 2 right) | medium | The stereo bus already pan-places mono sources. |

### Display

| Possibility | Size | Note |
|---|---|---|
| Scanlines with exact-area filtering (the `crt-pi` approach) | small | Overlaps [DISPLAY-010](display.md#display-010) and the F2 item (cosine → sin²) in `display.md`; decide between them, do not stack them. |

### Input and interface

| Possibility | Size | Note |
|---|---|---|
| Sirius Joyport: centre selector polarity | small | Atari mode with fixed sockets is implemented ([INPUT-007](input.md#input-007)), validated with Wavy Navy. AN0 follows the manual's prose/BASIC, contradicted by its table/Pascal; verify both physical Atari sockets with a two-controller title before treating centre as validated. Rear Apple analogue sockets remain outside this scope. |
| Drive widget: replace a disk by a click or a drop on the drive, say **why** a disk is locked (notch, header, damaged image, diverted), show the head position | small | The reasons already exist as states (`MediaNotch.h`, `DiskImage::integrityWarning()`, `diverted`). |
| Full screen: the menus come back when the pointer reaches the screen edge | small to medium | Kiosk has its own menu; this is for a full-screen session that is not a kiosk. |
| Notice of a new release — a notice only, no download, no install | medium | A network request at launch: opt-in, and absent from the browser build. |

### Test method

| Possibility | Size | Note |
|---|---|---|
| "Seen by the guest" tests for the host disk tools: the tool writes, the real DOS / ProDOS reads it back | medium | Partly done: `merlin_prodos_roundtrip` and `profile5_`/`profile10_prodos_roundtrip` put a file with `pom2_prodos` that the guest reads under ProDOS (skipped without their media). Still open: a volume POM2 formatted itself, and DOS 3.3 reading what `pom2_dos33` wrote. |
| Harte vectors over **every** opcode on every build | small to medium | Today a SHA-256-pinned subset runs (`tests/tomharte_*.manifest`). |
| A single-site mutation script (flip one line, expect one named test to fail) | small | Mutation controls are done by hand today. |
| Corpus titles: Karateka, Choplifter, Lode Runner, Space Quarks, and the six FLUX-track titles | varies | Bandits now supplies one real-FLUX capture in the optional protected corpus (19 FLUX positions read during boot); other captures remain useful. Feeds [VALIDATION-006](validation.md#validation-006). |

### Seen and not taken

- **Inbound port forwarding for the built-in network** — it opens a listening
  port on the host, which is the opposite of the loopback fence (CLAUDE.md §
  "The guest is inside the loopback perimeter"). Reopen only on a named need,
  together with [NETWORK-010](network.md#network-010), the
  Uthernet II's own inbound `LISTEN`.

<a id="game-companions"></a>

## Possibilities — game companions

Recorded 2026-11-06, on the same terms as the list above: **not a task**, no
ID and nothing scheduled. A companion is a window that reads one game's RAM
to show what the game knows. It would be the first game-specific code in
POM2, so taking it means deciding first that such code belongs here
([scope decisions](../decisions/project-scope.md)) and keeping it out of
the core (`src/companions/<game>/`).

**The map is the point.** The idea worth keeping is an **automap**: a window
that draws each map as the party explores it, with the avatar, a map picker
and per-tile notes. Build it as **one engine fed by a per-game profile**, not
as Nox-only code. A profile is data: how to recognise the game, the named
addresses, and the map's regions. The engine comes in two levels:

- **Trail map**: needs only position, i.e. map, X, Y, floor and facing. It
  draws the squares visited and the walking direction. Any game whose position
  is known gets one.
- **Tile automap**: also needs the game's view window in RAM and its tile
  graphics. The squares seen are drawn with the game's own tiles.

**Apple II games only**, and only their Apple II release. Every address comes
from that release running in POM2, never from a PC, C64 or GOG version of the
same title. GridCartographer-Mapping mixes them: its Ultima IV profile reads
the PC `avatar.exe`, its Ultima I-III profiles target GOG and its Realms of
Antiquity profile the TI-99. None of those apply.

| Possibility | Size | Note |
|---|---|---|
| The automap engine + **Nox Archaist** as its first profile (tile level) | medium | Modelled on [NoxArchaistCompanion](https://github.com/hasseily/NoxArchaistCompanion) (an AppleWin fork, read at `77fe10d`). It has **no licence**: reimplement from the RAM addresses, copy no code. Its region table derives from [GridCartographer-Mapping](https://github.com/hasseily/GridCartographer-Mapping) (MIT), which can be regenerated from there instead. Addresses checked: below. |
| Profiles for **Ultima V** and **Wizardry I** (Apple II releases) | small each, once the engine exists | The MIT GameLink profiles in GridCartographer-Mapping already name their Apple II position bytes: Ultima V on page zero (`$00/$01` X/Y, `$09` floor, `$0A` location, `$0F` facing, `$1F8/$1F9` dungeon position), Wizardry I at `$7594-$759A`. These are grade **E** until read on the running game, the way Nox's were. Both give a trail map at once. Whether Ultima V also has a tile window in RAM is not known. The user has Ultima V. |
| A **Deathlord** profile, Apple II release (tile level) | medium | [Deathlord-Companion](https://github.com/hasseily/Deathlord-Companion) (AGPL-3.0) has an automap: 64×64 maps, and dungeon levels of 16×16 packed four to a map, hence its zoom per quadrant. Reimplement from the addresses, as for Nox. |
| A **RAM search** panel: search for a value, filter by "changed", "unchanged", "increased"…, over main and aux, results sent to the debugger's watches | small to medium | POM2 has none. It is how a new game's map gets a profile, e.g. the Apple II Wizardry V, which has no published one. It is game-agnostic, so it raises no scope question. "Freeze a value" would come with it and stays opt-in. |

Seen around the same tools, **not** for now: a game text log from a hook on
the game's print routine (NAC's conversation log), RetroAchievements (needs
the RA team's approval, and its hardcore mode forbids rewind, state loads and
`POST /mem` writes), and a GameLink bridge to Grid Cartographer (Windows
only). Out of scope: changing a game's rules through CPU hooks
([Deathlord-Relorded](https://github.com/hasseily/Deathlord-Relorded)).

**What is already checked** — 2026-11-06, on a copy of the user's
*Nox Archaist v1.3.7 MB4c* HDV, booted on `--preset iic` with
`iic_expansion_card=mockingboard`, and read through `GET /mem`. The MB4c build
moved none of these addresses:

- Main RAM: map id `$2AF9`, map type `$267D` (`$FF` = combat, never observed),
  avatar X/Y `$6CEB`/`$6CEC`, food and gold `$704F`/`$7051`. The 17×11 view is
  at `$0800` and its visibility mask at `$08BB` (0 = visible). The avatar is
  **not** in the view buffer.
- Aux RAM: party names at `$1600 + k·$80 + $4B`, the "a game is loaded" gate.
  Tiles are 14×16 HGR, 2 bytes per line, LSB on the left: `$7000 + N·$20` for
  N < `$80`, `$8000 + (N−$80)·$80` frame 0 for animated ones. A view rebuilt
  from these matched the screen.
- NAC samples the RAM on the game's `$C000` read: sampled anywhere else, the
  visibility mask is caught half cleared. In POM2 that would be a null hook on
  `Memory`'s `$C0xx` slow path, checked with `pom2_bench` (unchanged hashes,
  no measurable cost; `docs/PERFORMANCE.md` §§ 8.2/8.5).

**Outline if taken**:
1. The engine and the profile format, with no ImGui and pinned by a test on
   synthetic RAM.
2. The `$C000` hook, or whatever sampling point the profile names.
3. A Tools panel (`PanelId::AutoMap`, `MainWindow_AutoMap.cpp`) that colours
   tiles with POM2's own HGR decoder.

Discovered maps are saved under `userConfigDir()`, **one set per game and per
party** rather than NAC's single global set, so two games do not mix. The game
and its version are told from RAM, not from the file name as NAC does.

## Possibilities — reach (research of 2026-11-18)

Ideas that need a scope ruling before they can be tasks.

- **Extending the [libretro core](../../libretro/README.md).** The initial
  frontend supports the //e Enhanced and the DIX PAL configuration. Candidates
  for later milestones include a //c profile and hard disk boot.
- **RetroAchievements** stays "not for now": RAppleWin is its only Apple II
  emulator, and hardcore mode forbids rewind, state loads and `POST /mem`.
- **librashader / slang shader presets**: possible behind the CRT pass, low
  value against the OpenEmulator composite pipeline POM2 already has.

Kept from the same research when its notebooks were removed (2026-12-24; they
are in git before that date). Web sources only, nothing tried in POM2:

| Possibility | Size | Note |
|---|---|---|
| Protection keys on the game port: Hayden's Applesoft compiler, Robocom Interface Module 1000/1500 | small | Both have a named program. AppleWin has them (1.30.20.0 and 1.30.18.0, [releases](https://github.com/AppleWin/AppleWin/releases)) [D]. |
| **Total Reprint** (4am, 2025) as a printer title | small | A hard-disk Print Shop ([A2Central](https://a2central.com/2025/07/total-reprint/)): an end-to-end test of the Grappler+ and ImageWriter path. Third-party disk: archive, never the repository. |
| Applesoft-level debugging: stop on a BASIC line, step by statement, see the variables | medium | Apple2TS 3.3.0 has it. POM2 already lists and tokenizes Applesoft. |
| Event viewer: soft switches, IRQs and slot accesses placed on the beam | medium | [Mesen](https://www.mesen.ca/docs/debugging.html) is the model; `MemoryVideoLog` and `/slot-log` hold part of the data. |
| RamWorks above 8 MB | small | `kRamWorksMaxBanks` stops at 128 banks; AppleWin goes to 16 MB, and A2osX 1.00 announces support up to 16 MB ([A2osX](https://github.com/A2osX/A2osX)). |
| softSP: SmartPort driven through a Disk II card | medium | Named ROM: DIYSP ([softsp](https://github.com/oliverschmidt/softsp)). Would reuse `SmartPortBusDevice`; of interest for accuracy, not demand. |
| Large hard disks in the browser on OPFS instead of IDBFS | medium to large | IDBFS keeps whole files in RAM. WASMFS is all or nothing, one report finds it slower on small I/O ([emscripten #24639](https://github.com/emscripten-core/emscripten/issues/24639)), and Safari's private windows lack OPFS. It touches the user's files: measure first. |
| Flathub package | medium | Its policy on a program that downloads firmware at run time was not checked. |

## Sprite Editor — Apple II Sprite Studio

Recorded 2026-12-18 from [pom2games at 1f61b49](https://github.com/habib256/pom2games/tree/1f61b49).
A Playground could draw the exact exported bytes on private copies of HGR
pages using POM2's video renderer. Move a sprite over a real background,
inspect all phases and compare XOR, masked drawing and background restoration
across two pages. Show memory costs per frame, phase and page.

Three HGR examples capture the design.

- **Dirtbike** keeps the logical width separate from the byte stride. Its
  13 × 13 wheel uses four frames of seven shifts at three bytes per row
  (1,092 bytes), indexed by frame then shift.
- **Wargalagaii** draws 2 × 1 cells with left, right or both dots lit.
  Moving two dots at a time gives shifts 0, 2, 4, 6, 1, 3, 5 and keeps
  colour parity. Offer tint variants, bit 7 conflict warnings and tables
  indexed by shift then frame.
- **hgrc** distinguishes transparent holes from opaque black with an editable
  coverage mask and optional black outline. Its standard masked export keeps
  data and masks in separate banks and preserves the background's bit 7.

Keep existing .p2spr projects and exports usable. Other possibilities include
multicolour DHGR with ChromaBreak's mask and ink phases, NeoWilderness-style
scaled columns and a command-line exporter for game builds.

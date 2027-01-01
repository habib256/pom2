# POM2 for RetroArch

POM2 emulates the Apple ][, ][+, //e, //e Enhanced, //c and //c Plus, each
in NTSC (60 Hz) or European PAL (50 Hz) timing. It starts in BASIC or boots
a 5.25-inch floppy, a 3.5-inch SmartPort disk or a ProDOS hard disk. A
Mockingboard, an AppleMouse and a Le Chat Mauve RGB card can be added, and
the picture can be any of eleven monitors, from a composite colour TV to
a green phosphor screen. The DIX profile adds PAL timing, a stereo
Mockingboard in slot 2 and a Le Chat Mauve Féline RGB monitor in slot 7.

## Build and install

If you have a release ZIP for your operating system and architecture, put
the file from `cores/` in RetroArch’s **Cores** directory, the file from
`info/` in **Core Info** and the `system/pom2` folder in **System/BIOS**.
Find these locations under **Settings → Directory**.

On iOS and tvOS, RetroArch installs cores itself, from libretro's buildbot
(**Online Updater → Core Downloader**, once POM2 is listed there). The core
builds for both (iOS and tvOS 13 or later, arm64) with the same CMake
arguments as the buildbot's templates; our CI compiles them on every
change.

RetroArch in a web browser links its core statically. The core builds as one
archive for it (`-DLIBRETRO_STATIC=ON -DLIBRETRO_SUFFIX=_emscripten`, with
Emscripten 3.1.46 as in libretro's image), holding the core and the emulator
library; our CI links that archive into a small frontend and runs it under
Node: it boots Dirtbike and replays a restored state frame for frame. The
build has no threads, as RetroArch's web build has none.

32-bit ARM: Linux armhf (Raspberry Pi OS 32-bit, armv7 handhelds) is
cross-compiled in CI and its ABI, media and disk persistence checks run under
qemu-arm; Android armeabi-v7a is compiled and its exports checked.

From a fresh source checkout, use CMake 3.16 or later and a native C++17
toolchain. The module-only build uses the same core as the SDK and skips
the desktop and browser frontends, including their ImGui setup and
GLFW, OpenGL and vcpkg dependencies. Set `POM2_ENABLE_SLIRP=OFF` to omit
the optional networking backend.

```sh
cmake -S . -B build-libretro -DCMAKE_BUILD_TYPE=Release -DPOM2_LIBRETRO_ONLY=ON -DPOM2_ENABLE_SLIRP=OFF
cmake --build build-libretro --config Release --target pom2_libretro --parallel
```

Copy `pom2_libretro.dylib` (macOS), `pom2_libretro.so` (Linux) or
`pom2_libretro.dll` (Windows) into RetroArch's **Cores** directory. Copy
`pom2_libretro.info` into its **Core Info** directory. Both files are in the
build directory, or its `Release` subdirectory with a multi-configuration
generator. RetroArch lists these directories under **Settings → Directory**.

For a combined desktop and module build, use `-DPOM2_BUILD_LIBRETRO=ON`
with the [desktop build dependencies](../README.md#build-it).

With the [C++ SDK](../docs/SDK.md) installed from the same checkout, the
frontend can also be configured on its own:

```sh
cmake -S libretro -B build-retro -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/path/to/sdk
cmake --build build-retro --config Release --parallel
```

## Firmware and disks

In RetroArch's **System/BIOS** directory, create a subdirectory named
`pom2` and put the ROMs there. Names are case-sensitive on Linux. You need
the system ROM and the character ROM of at least one machine; the
**Machine** option set to Automatic picks the first one present in the order
of this table. Every firmware entry in `pom2_libretro.info` is optional, so
RetroArch's "Check for Missing Firmware Before Loading" ("Missing Firmware
Notifications" in later versions) never refuses a player who has only the
][+ or //c ROMs; with no machine's ROMs at all, the core's own message names
what is missing.

| Machine | System ROM | Character ROM |
|---|---|---|
| Apple //e Enhanced | `apple2e.rom` | `apple2e_char.rom` |
| Apple //e | `apple2e_unenh.rom` or `342-0135-b.64.rom` | `apple2e_char_2k.rom` |
| Apple //c | `apple2c-32Kv0.rom`, `apple2c-16K.rom` or `3420033a.256` | `apple2e_char.rom` |
| Apple ][+ | `apple2p.rom` or `apple2.rom` | `apple2_char.rom` |
| Apple //c Plus | `apple2cp.rom` or `apple2c-plus.rom` | `apple2e_char.rom` |
| Apple ][ (1977) | `apple2o.rom` | `apple2_char.rom` |

A WOZ disk names the machines it runs on (INFO, or META's `requires_machine`
in an older image). With Automatic, the core starts the first of them whose
ROMs are present; a 13-sector (DOS 3.2) WOZ that runs
on the original Apple ][ starts that one first, because its programs are
mostly Integer BASIC, which a ][+ lacks. The original Apple ][ has no
autostart ROM: it powers on to garbage and the monitor's `*`, as the real
one did.

On Android, a disk picked through the system's file picker reaches the core
as a `saf://` path that only RetroArch can open: the core copies it once, by
RetroArch's VFS, into `pom2/content/` of the Save Files directory (an M3U
brings the disks it lists) and plays the copy. The original is never
written.

POM2's built-in Disk II PROMs can boot every disk, 13-sector ones included
(DOS 3.1/3.2: POM2 has its own 13-sector boot PROM too). Apple's always win
when they are present: put `disk2.rom` (P5) and `diskii_p6.rom` (P6) in the
same `pom2` subdirectory, and `disk2_13.rom` (341-0009) and
`diskii_p6_13.rom` (341-0010) for 13-sector disks.
With `ssi263a.bin` in the same folder, the SSI263 speech chip (the
Mockingboard with speech, the Phasor) speaks with the chip model computed
from it instead of the recorded phonemes.
Reference firmware SHA-256 hashes are in the
[test media manifest](../tools/test_media.sha256).

In RetroArch, choose **Load Core → Apple II (POM2)**. Choose **Start Core**
to reach the BASIC prompt. Try `PRINT 2+2` and press Return. To boot a disk,
use **Load Content** and select an image. The type and size choose the drive:

| Image | Drive |
|---|---|
| `.dsk`, `.do`, `.po` (140 KiB), `.nib`, `.woz`, `.d13`, 5.25-inch `.2mg` | Disk II, slot 6 |
| `.po` or `.2mg` of 400 or 800 KiB | 3.5-inch SmartPort, slot 5 |
| `.hdv`, or a larger `.po` or `.2mg` | ProDOS hard disk, slot 7 |

On a //c the 3.5-inch and hard disks hang off the rear disk port and boot
through the //c's own firmware.

A `.zip`, `.7z` or `.gz` opens as its contents. A zip or a 7z with one disk
loads that disk; with several, a playlist of them in name order, ready for
Disc Control; with its own `.m3u`, that playlist. A 7z packed with LZMA, LZMA2
or PPMd opens (what 7-Zip writes by default); an encrypted one, or one packed
with Deflate or BZip2, is refused with that reason and has to be unpacked
first. The core unpacks it once into
`pom2/archives` in the save directory, so its disks keep their private copies
from one session to the next.

The exchange formats of the Apple II world open the same way, unpacked once
into `pom2/archives`; the original file is never written:

| File | Becomes |
|---|---|
| `.shk`, `.sdk`, `.bxy`, `.sea` (ShrinkIt) | each disk it holds, a playlist when there are several; files become a ProDOS data volume with their types (140 KB, 800 KB or a hard disk, the smallest that holds them). That volume has no boot code: put it in drive 2 beside a ProDOS boot disk |
| `.dc`, `.dc42`, a DiskCopy `.image` | the 400 KB, 800 KB or 1.44 MB disk inside, checksums checked |
| `.a2r` (Applesauce flux capture, A2R 2 or 3) | a WOZ 2.1 with one revolution of flux a quarter track: Applesauce's own solved loop when the file has one, otherwise the point where the flux repeats |
| `.app` (Trackstar disk image) | a write-protected WOZ containing the recorded whole tracks and any half tracks |

Uncompressed, Huffman-squeezed, LZW/1 and LZW/2 ShrinkIt archives are read; a GS/OS
resource fork is left out, and the notification says so.

A program loads without a disk, at the BASIC prompt:

| File | Loaded | Started with |
|---|---|---|
| `.bas` | an Applesoft listing in text, tokenized to `$0801` | `RUN` |
| `.bin` | at the address its name gives (`GAME#062000.bin`, CiderPress's convention), its AppleSingle or DOS 3.3 header gives, or `$0803` | `CALL` to that address |
| `.wav`, `.aci` (cassette) | from the tape, by the machine's own ROM | `LOAD`, then `RUN` for recognized BASIC tapes |

A tape is read before the machine starts, the way the Monitor's READ reads
it, to know what it holds. An Applesoft program picks a ][+ or a //e
(Automatic machine) and the core types `LOAD` and `RUN`; an Integer BASIC
program picks the original Apple ][, whose ROM has Integer BASIC, and the
core enters BASIC with Ctrl-B first. Both the header and the program record
must pass their checksum for automatic startup. When the header passes and
the program record fails, the tape is mounted for manual loading and the
frontend reports the checksum failure. A machine-code tape does not say where
it loads: the notification says so, and you type the Monitor's `START.ENDR`
from its instructions. The //c and //c Plus have no cassette port. Loading
takes as long as the tape plays, 10 to 30 seconds for a small program; fast
forward shortens it.

## Core options

Open **Quick Menu → Core Options**. The options are grouped in five
categories, and RetroArch shows them in French when its language is French.
Options marked *(restart)* take effect at the next **Load Content** or
**Restart**; the others apply at once.

| Category | Option | Values |
|---|---|---|
| System | Machine *(restart)* | Automatic, //e Enhanced, //e, ][+, ][, //c, //c Plus |
| | Video standard *(restart)* | Automatic, NTSC 60 Hz, PAL 50 Hz |
| | Processor *(restart)* | The machine's own, NMOS 6502, 65C02 (][, ][+ and //e; picking the machine's own CPU — NMOS on the ][, ][+ and //e, the 65C02 on the //e Enhanced — changes nothing, and its save states load either way; a ][ with a 65C02 keeps its own board's colour-burst window: [B] Sather, *Understanding the Apple II* pp. 8-5, 8-11 (OCR text), the gate is the board's video timing, not the CPU's) |
| | Accelerator *(restart)* | Automatic (the //c Plus at 4 MHz), None, Zip Chip, FASTChip |
| | No-Slot Clock *(restart)* | Emulated time, Host clock, Absent |
| | Auxiliary memory *(restart)* | 64 KiB, RamWorks 256 KiB, 512 KiB, 1, 3 or 8 MiB (//e) |
| | DIX preset *(restart)* | Automatic, Always, Never |
| Video | Display | Automatic, three composite colour tables, OpenEmulator composite signal, AppleWin NTSC monitor or TV, POM2's saturated NTSC (AppleWin's monitor decoding, stronger colour), monochrome white, green or amber, RGB |
| | PAL monitor | JVC TM-1010PN, Philips CM8802 (a PAL //e in a composite colour mode: how the monitor answers TEXT and graphics on one screen) |
| | PAL cross-colour | 0 to 100 %, 50 % by default (the dot texture a PAL //e line keeps where its luminance trap is out; same scope) |
| | Le Chat Mauve RGB card *(restart)* | Automatic (DIX), Absent, Installed |
| | Frameskip | Off, Automatic, Threshold (skip drawing when RetroArch's audio buffer runs low) |
| | Frameskip threshold (%) | 15 to 60 (shown with Threshold) |
| Audio | Sound card *(restart)* | Mockingboard A/C, Mockingboard with SSI263 speech, MEGA Audio (FPGA 6522, interrupt one cycle late), Phasor, Absent |
| | Mockingboard slot *(restart)* | Automatic (4, or 2 beside the mouse), 4, 5, 2, 1, 7 (the Phasor's too) |
| | MIDI card *(restart)* | Absent, Passport MIDI Interface (slot 2 first, to RetroArch's MIDI output). Hidden with a //c selected in the v2 options menu. |
| | Speaker volume, Mockingboard volume | 0 to 200 % |
| | Disk drive sounds *(restart)* | Off, On |
| | Disk drive sound volume | 0 to 200 % |
| Input | Analog dead zone | 0 to 30 % |
| | Analog sensitivity | 50 to 200 % |
| | Joystick axes | Normal, invert X, Y or both, swap X and Y |
| | Swap joystick buttons | No, Yes |
| | Alt keys are the Apple keys | Yes, No |
| | Uppercase keyboard | Automatic (][ and ][+), Always, Never |
| | Game pad profiles | Automatic, Off (while port 1 is the Apple II joystick) |
| | AppleMouse in slot 4 *(restart)* | Absent, Installed |
| | AppleMouse model *(restart)* | Automatic, Apple MCU firmware, AppleWin model |
| | Mouse speed | 25 to 300 % |
| Disks | Fast disk loading | Enabled, original drive timing |
| | Disk II drive 2 *(restart)* | Empty, next disk of the playlist |
| | Disc Control drive | Drive 1, Drive 2 |
| | Write-protect every disk | No, Yes |
| | Disk save interval | 1 to 30 seconds |
| | Disk II firmware *(restart)* | Apple's when present, POM2's own |

Disk drive sounds play MAME's recordings of the motor, the head and the
door. The release ZIP carries them in `system/pom2/floppy_samples`: copy
that folder next to the ROMs. With run-ahead each head step is heard once, on
the frame RetroArch shows, and loading a state picks up the motor where the
state left it.

Every configuration has save states, the //c Plus, the speech Mockingboard
and hard disks included. A hard disk's state holds only the blocks the game
changed since the original image, up to 8 MiB of them; a //c's hard disk on
its rear port is one exception, a hard disk ejected for another kind of disk a
second, and content started from a `.wav` or `.aci` tape the last: it has no save states while its tape is in the deck, which is the whole session. RetroArch
says so in the notification it shows when the content starts, which also
names the machine and its cards.

## The picture: POM2's CRT shaders

The release ZIP carries the CRT pass of the POM2 desktop as RetroArch slang
shaders: scanlines drawn on the beam, a slight curvature, phosphor afterglow,
optional shadow mask, glow and analog RGB cable. It is the same shader code,
with the same defaults and the same per-monitor presets as the desktop, with
two differences: it draws at the size of RetroArch's viewport, where the
desktop draws at the size of its screen panel in the interface's units
(half the physical resolution each way on a 2x screen under macOS or
Wayland; physical pixels on Windows and X11), and the
afterglow fades once per frame RetroArch shows. The header of
`shaders_slang/pom2/shaders/pom2-glass.slang` lists them.

1. Copy the ZIP's `shaders` folder into RetroArch's **Shaders** directory
   (**Settings → Directory → Video Shaders**). This adds
   `shaders_slang/pom2/` and `presets/POM2/POM2.slangp`.
2. Turn on **Settings → Video → Shaders → Video Shaders** once. RetroArch
   leaves shaders off by default on computers.

That is all: RetroArch loads `presets/POM2/POM2.slangp` by itself every time
it starts POM2, and only for POM2. It is the colour monitor's look. For
another monitor, choose a preset in **Quick Menu → Shaders → Load Preset →
shaders_slang → pom2**, then keep it with **Manage Presets → Save Core
Preset** (**Save Preset** in RetroArch 1.21 and earlier):

| Preset | For the display |
|---|---|
| `pom2-composite.slangp` | The composite and AppleWin colour modes, and RGB |
| `pom2-monochrome.slangp` | Monochrome green or amber (text glows) |
| `pom2-monochrome-white.slangp` | Monochrome white |
| `pom2-rgb-peritel.slangp` | RGB through Le Chat Mauve's Péritel (SCART) socket: a 5.5 MHz analog cable softens 560-dot detail |

Every setting can be changed during play in **Quick Menu → Shaders → Shader
Parameters** (brightness, contrast, saturation, hue, sharpness, persistence,
phosphor gamma, scanlines, curvature, centre lighting, mask type and
strength, luminance gain, bloom, analog bandwidth). The shaders run with the
Vulkan, Metal, Direct3D 11/12 and GL core video drivers.

### On Batocera

Batocera names the shader itself each time it starts RetroArch, so the core
preset above is never loaded there: POM2's presets have to be Batocera
*shader sets*. `batocera/boot-custom.sh`, in the Linux ZIPs, declares them at
every boot, along with the core. Written for Batocera 44:

1. Copy `cores/pom2_libretro.so` and `info/pom2_libretro.info` to
   `/userdata/bios/pom2/core/`, and your ROMs to `/userdata/bios/pom2/`.
2. Copy the folder `shaders/shaders_slang/pom2` to `/userdata/shaders/pom2`.
3. Copy `batocera/boot-custom.sh` to `/boot/boot-custom.sh` (the BATOCERA
   partition; `mount -o remount,rw /boot` over SSH). If you already have one,
   add the function `pom2_install` and its call to it. Restart.
4. Choose **libretro: pom2** as the emulator of the Apple II system.

The colour monitor, `pom2-crt`, is then the Apple II default. For another
one, set **Game Rendering & Shaders → Shader Set** to `pom2-crt-monochrome`,
`pom2-crt-monochrome-white` or `pom2-crt-peritel`. A shader set already
chosen there, for all systems, for the Apple II or for one game, wins over
the default: put it back to **Auto**, or choose `pom2-crt`. The default
applies to the whole Apple II system, MAME's libretro core included.

## Controllers

Choose the controller type in **Quick Menu → Controls → Port 1 Controls →
Device Type**.

| Port 1 type | D-pad and left stick | B | A |
|---|---|---|---|
| Apple II joystick (default) | Joystick axes | Button 0 | Button 1 |
| Keyboard: arrows | Arrow keys, repeating while held | Space | Return |
| Keyboard: I J K M | I, J, K, M | Space | Return |
| Keyboard: W A S D | W, A, S, D | Space | Return |

In every mode Start types Return, Select types Escape, L3 opens the
on-screen keyboard and R3 inserts the next disk of a playlist. Port 2's
joystick drives paddles 2 and 3 and push button 2, for two-player paddle
games.

### Game pad profiles

A known game gets its keys on the RetroPad by itself, and **Quick Menu →
Controls** names them ("Key U: Dig left"). The game is found by the title on
a WOZ disk, or by the file name. POM2 ignores balanced tags such as
`(1984)(Publisher)[cr]`. An unmatched opening bracket keeps the following
words in the title. A leading `The` is ignored as a separate word, so
`The_Tetris.woz` matches Tetris and `TheTetris.woz` keeps its full name. A game
that plays with an Apple II joystick keeps the D-pad on the joystick and B/A
on its buttons; its profile only adds its other keys (pause, start, the
second player). A game played at the keyboard gets its movement keys on the
D-pad and its actions on the buttons. Every profile was read off the game's
manual or reference card. Turn them off with **Game pad profiles → Off**;
they apply while port 1 is the Apple II joystick.

- Keyboard games: Apple Panic, Aztec, Gorgon, Snake Byte, Sneakers, Swashbuckler, Ultima II, Ultima III: Exodus, Ultima IV: Quest of the Avatar, Ultima V: Warriors of Destiny, Wizardry: Proving Grounds of the Mad Overlord.
- Joystick games, with their extra keys: Airheart, Archon, Archon II: Adept, Arkanoid, Beyond Castle Wolfenstein, Bruce Lee, Bubble Bobble, Cannonball Blitz, Captain Goodnight and the Islands of Fear, Castle Wolfenstein, Championship Lode Runner, Choplifter, Crisis Mountain, Dig Dug, Galaxian, Gauntlet, Hard Hat Mack, Jumpman, Karateka, Lode Runner, Miner 2049er, Ms. Pac-Man, Pac-Man, Paperboy, Serpentine, Spy's Demise, Star Blazer, Tetris.

Port 4 is the same for the mouse: **Mouse (for netplay)**.

Port 3 is the keyboard **for netplay**. RetroArch's netplay sends each
player's joypad and, from a port set to the keyboard device, its keys; it
never sends the keys a core receives as typed characters. With **Port 3
Controls → Device Type → Keyboard (for netplay)**, the core reads the
keyboard as a device every frame, on a US layout, and ignores typed
characters, so both machines see the same keys and a rollback replays them.
Leave it on None to play alone: typed characters follow your own layout.

## Netplay

Every frame of the core is deterministic: two machines given the same
content and inputs keep the same state byte for byte, a rollback replays
exactly, and a player who joins takes the host's state and stays in step —
on every machine, the //c Plus at 4 MHz included, with a .dsk, a WOZ (weak
bits and the platter's drift are functions of the emulated time), a 3.5-inch
or a hard disk. A state names its disks by their content, not by where each
player keeps them. `tools/libretro_netplay.py` checks all of it, and CI runs
it on every package (`pom2_libretro_netplay`).

Both players need the same content, the same core options and the same
firmware in `system/pom2`. `ssi263a.bin` is the exception: it gives the
SSI263 speech chip the chip model's voice, which only changes what that
player hears — the state is the same bytes with either voice. A player
whose RetroArch gives no save folder (or whose copy another instance holds)
still plays: the disks can be written, in memory, and nothing is kept. The game pad
profile travels with the state: a player who joins takes the host's, even
when the two keep the disk under different file names. Joining a game writes the host's disks into your own save copies of
that game (`pom2/disks/<game>/`): copy the folder aside first if you want to
keep your own progress. Set Port 3 to
the keyboard for games played at the keyboard. The No-Slot Clock starts at
the host's date; the joining player gets it with the host's state. For the
AppleMouse (Apple II DeskTop, MousePaint), set **Port 4 → Mouse (for
netplay)**: RetroArch's netplay sends a mouse only from a port set to the
mouse device; left on None, the core reads the mouse beside port 1's pad.

## Achievements and cheats

The core gives RetroArch a memory map in the layout RetroAchievements uses
for the Apple II: main RAM at `$00000`, the language card's `$D000` bank 1
at `$0C000`, bank 2 at `$0D000` and its upper RAM at `$0E000`, then the same
in auxiliary RAM from `$10000` — AppleWin's arrangement, which RAppleWin
gives RetroAchievements. Every piece is a power of two long, so RetroArch's
cheat search accepts the map too.

RetroAchievements finds a game by the MD5 of the whole disk file, or of the
first disk of an `.m3u`. rcheevos maps `.dsk`, `.nib` and `.woz` to the
Apple II and hashes any other extension (`.po`, `.do`, `.2mg`) the same way,
whole file, so every format the core opens can be identified — the hash
just has to be linked to the game on RetroAchievements. The core never writes the original file — a guest's
writes go to a private copy in the saves folder — so a disk keeps its hash
after a game saves to it. The default machine is NTSC, as RAppleWin's is:
a timed leaderboard counts 60 frames a second.

Cheats use the same addresses, in hexadecimal: `0400:C1` writes `$C1` at
`$0400` before every frame, `0400?C5:C1` only while the byte holds `$C5`,
and `AAAAAAVV` is the eight-digit form of cheat files. A leading `$` or
`0x` may precede the eight digits. For example, `$000400C1` writes the
same byte as `0400:C1`. Use the colon form for a comparison. Join several
codes with `+`. One malformed code invalidates the group.

## Save and resume

Save normally inside the game. POM2 stores each writable side in its own
private copy in RetroArch's **Save Files** directory, at
`pom2/disks/<game>/<disk file>`. `<game>` is the name of what you opened
(`Ultima IV` for `Ultima IV.m3u`, `Karateka` for `Karateka.woz` or
`Karateka.zip`, `Game` for `Game.dsk.gz`: an archive names the folder, not the
disk inside it) and the disk keeps its file name. The original images retain
their original bytes; reopen the same image, playlist or archive to resume.

- **Names.** The same on every platform, so a save folder synced between a
  PC and a phone matches: printable ASCII only, with no `<>:"/\|?*`, no
  trailing dot or space and no Windows device name (`CON`, `NUL`, …), at
  most 64 characters before the hash suffix, including the underscore that
  protects a device name. Latin letters lose their accents (`Énigme` → `Enigme`),
  any other non-ASCII character becomes `_`, and a name that had to change is
  followed by `[<8 hex digits>]`; a name macOS stores decomposed gives the
  same copy as its composed twin. A portable extension is a dot followed
  by one to seven ASCII letters or digits. In the archive cache, a leading
  dot or space gets an underscore in front so the file stays visible.
- **Which copy is a disk's.** A `.source` file beside each copy records the
  original's SHA-256 and where the original sits in the game's folder. The
  first disk opened under a name takes it. The same image at another place
  of the game (two blank `SAVE.DSK` in two folders of one playlist) gets
  `SAVE (2).DSK`, `SAVE (3).DSK`, …; another image under that name (a second
  game with the same names, a new revision) gets `<disk> [<8 hex digits>]`.
  Each disk finds its own copy again whatever the playlist's order, and a
  disk moved inside its game's folder keeps its copy.
- **Copies of libretro v1.2.3**, which were named by hashes, move to the new
  name the first time their game is opened. v1.2.3 kept one copy per folder
  the game was opened from: when the new name is already taken, the copy
  that holds progress is played (the newer one if both do) and the other is
  kept beside it as `<disk> [old <8 hex> <8 hex>]`.

A locked image
or read-only file reports write protection to the guest.

**Quick Menu → Save State / Load State** captures the running machine,
including its active disk, keyboard, audio and position within the video
frame. This works with BASIC, Disk II, DIX and Apple II DeskTop.
Enable **Settings → Frame Throttle → Rewind** to move back through play.
State availability depends on the attached cards. Use in-game disk saves
for configurations where RetroArch reports that states are unavailable.
Disk changes made on another side persist across a rewind. When two
instances open the same saved side, the first holds the write lock and the
second can read its latest committed data.
Restore a state with the same disk images (named by their content, not
their paths), in the same playlist order, with the firmware and hardware
configuration that produced it.

The state buffer is fixed for each play session. Starting BASIC still
reserves room for a hot-inserted 800 KiB SmartPort disk. For a larger WOZ,
load it directly or list it in the playlist at startup so the core can
reserve enough space. A disk that outgrows the buffer can still be played,
and the first failed save reports the limit. Embedded WOZ snapshots support
images up to 16 MiB. Apple II DeskTop snapshots preserve SmartPort 2IMG
sector data and AppleMouse motion. Writable 2IMG disks use the existing
private working copy for write-back after restoration.

## Change disks during a game

For a game with multiple disks, open an `.m3u` playlist through **Load
Content**. Put one disk path on each line, in playing order. Relative paths
start in the playlist's folder. To label a disk in the menu, add a vertical
bar and a name after its path. A playlist for a two-sided game might look
like this.

```text
Adventure A.dsk|Side A
Adventure B.dsk|Side B
```

A playlist can contain up to 256 disks. Local files and frontend copies
accept LF, CRLF and CR line endings, including a mix in one file. Use UTF-8
for labels. POM2 also reads Windows-1252 bytes in labels after `|` or in
`#EXTINF`. An empty disk image or a null byte in the playlist makes the
whole list fail. For frontend copies, POM2 checks the disk count and null
bytes before copying any disk. Give every row a path before the label.
A list of comments alone has no disk to load.

For an M3U inside a ZIP or 7z, POM2 first looks for each path as written.
If that fails, it tries a unique match allowing case and composed accent
differences. Legacy member names with invalid UTF-8 are read as CP437.
POM2 warns and skips missing or ambiguous entries, rows containing a null
byte and empty disk images. A skipped row loses its label. If no rows match,
POM2 falls back to the available disks in natural order. Blank lines and
comments do not count towards the 256 entries. When reopening an unchanged
archive, POM2 restores zero-byte cached copies of nonempty files.

When the game asks for the other side, open **Quick Menu → Disc Control**,
choose **Eject Disc**, change **Current Disc Index**, then **Insert Disc**.
Resume the game to continue from the same point. If you started from a single
disk, **Load New Disc** lets you select another image during play.
[RetroArch disc swapping guide](https://docs.libretro.com/guides/disc-swapping/).

Games that use two 5.25-inch drives (Ultima, Wizardry, The Bard's Tale) can
have both: set **Core Options → Disk II drive 2** to **Next disk of the
playlist** and reload; the playlist's second disk starts in drive 2. Set
**Disc Control drive** to **Drive 2** to change the disk in drive 2 with Disc
Control and R3, and back to **Drive 1** for the boot drive. Each drive's disk
keeps its own private copy, and a save state holds both. One disk in both
drives has one copy, saved by the drive that took it first: what the game
writes through the other drive stays in memory (and in save states), never
in a file.

Frontends with LED support can map **LED 0** to the Disk II read indicator.

## DIX and AppleMouse

Open the supplied DIX 800 KiB image. The core recognizes both documented
DIX-fix images by their contents and starts the PAL configuration. At the
menu, press Left then Return to start the automatic tour on the reference
image. Other releases can use **Core Options → DIX preset → Always**.
Reload the content after changing profiles. The framebuffer uses the card's
RGB palette, and the core delivers 44.1 kHz stereo at 50.08 video frames/s.

To use a mouse in Apple II DeskTop, set **Core Options → AppleMouse in slot
4** to **Installed**, reload the disk and move the host mouse. Put
`mouse_341-0270-c.bin` in the same firmware folder as the //e ROMs. With
`mouse_341-0269.bin` present the core also emulates the card's MCU firmware.

## Play Dirtbike

Select [DIRTBIKE.dsk](../packaging/disks/DIRTBIKE.dsk) as the content. Centre
the left stick during startup so the game calibrates the joystick. Use a
RetroPad on port 1. The text “DIRTBIKE – APPLE II+ 48K” appears while the
disk loads. At the graphical title, press Start to open the track menu and
Start again to begin the race.

**Quick Menu → Core Options → Fast disk loading** speeds up active floppy
reads by default. Choose **Original drive timing** to turn it off.

| Control | Apple II input | Dirtbike |
|---|---|---|
| Left stick or D-pad | Joystick axes | Lean left/right, move through menus |
| B | Push button 0 | Throttle, select |
| A | Push button 1 | Brake |
| Start | Return | Confirm |
| Select | Escape | Menu |
| L3 | Show/hide on-screen keyboard | Type a name |
| R3 | Insert the next disk in the list | Change sides |

With the on-screen keyboard open, use the D-pad to select a key and B to
type it. Y switches case and symbols, X deletes, Select types a space and
Start enters Return and closes the keyboard. The **Analog dead zone**
and **Analog sensitivity** core options take effect during play.

The computer keyboard also works. In Dirtbike, J/L lean, A applies full
throttle, Z half throttle and Space brakes. If RetroArch intercepts letter
keys as hotkeys, turn on **Game Focus** (Scroll Lock by default).

The module uses the MIT-licensed
[libretro API header at ae22debd](https://github.com/libretro/libretro-common/blob/ae22debd425c33fe355ac2e51d9a140d7e8b3fa6/include/libretro.h).

## Compatibility and distribution

The [compatibility report](../docs/audits/libretro-compatibility-2026-11-23.md)
lists the firmware, media, guest actions, timings and reproduction commands
for POM2 and AppleWin. To replay the complete DIX tour through the built
module, run this command from the source checkout.

```sh
python3 tests/libretro_profiles.py build-libretro/pom2_libretro.dylib roms dix packaging/disks/DIX-fix.po --full
```

The [native package workflow](../.github/workflows/libretro.yml) builds
Linux x64, Linux arm64 (Raspberry Pi and other ARM boards), macOS arm64,
Windows x64 and Android arm64 (`pom2_libretro_android.so`, built with the NDK
and not run in CI); it also builds Linux armhf, Android armeabi-v7a and the
static web core, which are checked but not packaged. Each runner checks the extracted
module, starts Dirtbike in RetroArch, closes the process during boot and
verifies that the next launch resumes from the saved state. Core releases
use the `libretro-v*` tag series and include checksums and verification
results. The core metadata, firmware names and user guide are ready for
upstream review. Inclusion in the Core Downloader is handled by Libretro.
[Upstream core integration](https://docs.libretro.com/development/cores/developing-cores/#add-your-core-to-libretro-infrastructure).

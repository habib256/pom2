<div align="center">

# POM2 — Apple II emulator for desktop and web

POM2 is an open-source **Apple II emulator** for **Windows, macOS, Linux and
Raspberry Pi**, with a **WebAssembly** build you can play in your browser.
It emulates the Apple II, II Plus, **Apple IIe**, **Apple IIc** and IIc Plus,
with 50 Hz **PAL** profiles, **Le Chat Mauve** RGB (Péritel/SCART) and
**bit-level Disk II** emulation for WOZ floppy images.

[![Play the PAL Apple IIc demo in your browser](https://img.shields.io/badge/WebAssembly-Play%20the%20Apple%20IIc%20demo-blue?style=for-the-badge)](https://habib256.github.io/pom2/wasm/)
[![Download POM2](https://img.shields.io/badge/Download-POM2-2ea44f?style=for-the-badge)](https://github.com/habib256/pom2/releases/latest)

[Project website](https://habib256.github.io/pom2/)

![POM2 running Wilderness on a PAL Apple //c, with a Monitor II frame, keyboard and drive controls](pic/POM2-default-desktop.png)

GPL-3.0

</div>

**[Why POM2](#why-pom2) · [Start playing](#start-playing) · [What's inside](#whats-inside) ·
[Bundled disks](#bundled-disks) · [Controls](#handy-controls) · [Build it](#build-it) ·
[Documentation](#documentation)**

> **v1.3.5:** [What's new](docs/releases/v1.3.5.md) ·
> [Downloads and checksums](https://github.com/habib256/pom2/releases/latest)

Untagged changes on `main` after a release are described in [CHANGELOG.md](https://github.com/habib256/pom2/blob/main/CHANGELOG.md);
tagged packages follow their release notes.

## Why POM2

- **It keeps time with the beam.** Video modes follow changes made in the middle
  of a scanline, the PAL profiles run real 312-line, 50 Hz timing, and the
  6502/65C02 cores match the Tom Harte test vectors' per-instruction cycle
  counts. The [DIX](https://github.com/Fr3nchT0uch/DIX/) demo anthology is the
  [benchmark](docs/test_corpus.md).
- **The silicon is the reference.** Hardware claims in the source carry a grade,
  from A (measured on a real machine) through datasheets, ROM disassembly and
  other emulators down to F (admitted unknown). Where a document contradicts
  another emulator, the document wins.
- **It looks and sounds like your desk in 1984.** Composite and CRT rendering,
  a monitor frame, drive artwork, a clickable keyboard, and the chatter of the
  drive and the printer. The [3D voxel view](pic/POM2-voxel-view.png) lets you
  orbit the Apple II screen.
- **Your disks behave like disks.** Writes reach the image file about a second
  after the drive goes quiet, with no eject. Write protection is the file's
  read-only bit, so it follows the disk into any drive or emulator.
- **It is made for looking inside.** Hold F6 to rewind, step through a
  bank-aware debugger, trace ProDOS and CP/M calls, or watch the flux pass under
  the Disk II head.

## Start playing

### In RetroArch

Download the POM2 libretro core from its
[release page](https://github.com/habib256/pom2/releases/tag/libretro-v1.3.5):
one ZIP per platform (Linux, macOS, Windows, Android), with the core, its
`.info` file and the CRT shader presets. It runs an Apple ][, ][+, //e,
//e Enhanced, //c or //c Plus, in NTSC or PAL. It boots floppies, 3.5-inch
disks and ProDOS hard disks, with a Mockingboard, an AppleMouse and eleven
monitor styles chosen from RetroArch's core options. Play with a keyboard or
a RetroPad, run DIX in PAL with Mockingboard stereo, and earn achievements
through the core's memory map. The core saves each writable disk side in a
private copy. Open an M3U playlist to switch sides during play.
[Install, build, firmware, options and controls](libretro/README.md).

### In a browser

[Launch POM2](https://habib256.github.io/pom2/wasm/). It opens a PAL Apple //c
with a Mockingboard 4c and the DIX-fix demo disk. The browser build follows
`main`, so it may differ from a tagged release.

Drop a disk image onto the canvas to boot it, or onto an empty drive to insert
it without rebooting. **File → Import disk and boot...** also opens a file
selector. To keep your disks and changes, save a session or enable Automatic
resume; see [browser disk import](docs/USER-GUIDE.md#browser-disk-import) for
the limits.

### On your computer

[Download a package](https://github.com/habib256/pom2/releases/latest), unpack
it and launch POM2. Keep the executable and its accompanying folders together.

| Platform | Package |
|---|---|
| Linux x86-64 | `POM2-v<version>-x86_64.AppImage` |
| Linux ARM64 desktop | `POM2-v<version>-aarch64.AppImage` |
| Raspberry Pi 3–5 | `POM2-v<version>-raspberry-aarch64.AppImage` |
| Raspberry Pi 4 / Pi 400 | `POM2-v<version>-pi400-aarch64.AppImage` |
| macOS 10.15+ | `POM2-macOS-v<version>.dmg` — Intel and Apple Silicon |
| Windows 10/11 x64 | `POM2-Windows-v<version>.zip` |
| Self-hosted browser | `POM2-v<version>-web-wasm.zip` |

- **Linux:** make the AppImage executable before opening it. If FUSE is
  unavailable, add `--appimage-extract-and-run`.

  ```bash
  version=1.3.5
  chmod +x "POM2-v${version}-x86_64.AppImage"
  "./POM2-v${version}-x86_64.AppImage"
  ```

- **macOS:** open the `.dmg` and drag **POM2** into *Applications*.
- **Windows:** unzip anywhere and keep `POM2.exe` with the folder it came in.

If macOS or Windows blocks the first launch, the
[release notes](https://github.com/habib256/pom2/releases/latest) explain how to
allow POM2.

### First steps

1. **Accept the ROM download** when POM2 offers it. Apple's firmware is not in
   the package ([why, and the alternatives](#roms)).
2. **Pick a machine** in **Machine → Profile**. The first launch uses an
   enhanced PAL //e.
3. **Insert a disk.** Drop an image onto the window, or open **File → Disk
   Library** for the [included disks](#bundled-disks). **File → Recent disks
   (insert and boot)** lists up to 12 images, newest first. Identical names
   show their folders. To change disks without rebooting, use **F2**.

New to the Apple II? **Machine → Open configuration profile** has two ready
machines, **Basic //e** and **Basic //c** (or **Simple setup for beginners** in
the Welcome window, or `POM2 --config-profile "Basic //e"`). POM2 restarts on
one with sound, a hard disk and 3.5" drives, the screen large and the drives
beside it, and leaves your own configuration alone.

POM2 reads `.dsk`, `.do`, `.d13`, `.po`, `.nib`, `.nb2`, `.woz`, `.moof`, `.2mg`,
`.hdv` and `.image` (a raw 400K/800K/1.44 MB 3.5" image, or a larger hard-disk volume). A `.zip`, `.7z` or `.gz` holding
one opens too, in the browser as well. The desktop version also takes an http(s) URL or a
`tnfs://` URL, a ShrinkIt archive (`.shk`, `.sdk`, `.bxy`), a DiskCopy 4.2 image
(`.dc`, `.dc42`) or an Applesauce flux capture (`.a2r`), and keeps the guest's
writes in a local copy: the original file is never written. An archive of several
disks (a game's sides) mounts the first; the drive's change button in
**Drives**, or its entry in the **File** menu, swaps in the others. An archive
that carries its own `.m3u` playlist mounts the disk the playlist names
first, and the change button offers the playlist's disks in its order.
Trackstar captures (`.app`) open as write-protected WOZ images. In the
Disk Library, open **View contents** to inspect and extract files from
ProDOS, DOS 3.2/3.3, CP/M, Pascal, RDOS, Gutenberg, Infocom and SmallDOS images
(and the halves of an 800 KB UniDOS, AmDOS or OzDOS disk) and from ShrinkIt, Binary II,
AppleSingle and BinSCII archives, with previews of many document and picture formats. A disk
image or an archive found inside opens in place (**Open contents**), a preview
saves as PNG, text or CSV, and an AY tune (PT3, YM, VGM, MB1, Electric Duet) plays in the AY Keyboard.

New to the Apple II? With no disk inserted the machine keeps trying to boot, so
press **F11** to reach the BASIC prompt, type `PRINT "HELLO, APPLE II!"` and
press Return.

### ROMs

POM2 redistributes no copyrighted firmware. Desktop packages and the source
repository carry no ROM, and the first desktop launch offers to download them in
one click. The browser demo cannot download them, so it keeps the //c and //e
ROMs that run the disks POM2 ships.

- **A ROM is missing or damaged:** **Help → ROM Status** says which one, and
  **Download missing ROMs** fetches it from POM2's
  [ROM archive](https://archive.org/details/pom2_firm_202612), with the
  [RetroBIOS](https://github.com/Abdess/retrobios) collection as a fallback.
  POM2 checks every file's size and SHA-256 before installing it.
- **Updating the Windows zip or a tarball:** the ROMs are in the old copy's
  `roms/` folder. Move them to the new one, or download them again.
- **You already have a dump,** under any name or as a MAME romset `.zip`: drop
  it onto the window, or use **Import ROM file...** in ROM Status. POM2
  recognises it by its SHA-256, installs it under the name it looks for and
  starts the machine if none runs; a running one takes it at the next machine
  switch or restart. A file it cannot identify is left alone.

## What's inside

| Area | What you get |
|---|---|
| **Machines** | Nine profiles: ][, ][+, unenhanced and enhanced //e, //c, //c Plus, and PAL versions of the unenhanced //e, the enhanced //e and the //c |
| **Memory and speed** | Language Card, //e auxiliary memory, RamWorks III, Saturn 128K, Slinky; TransWarp, Zip Chip, FASTChip and the //c Plus's 4 MHz |
| **Video** | Text 40/80, lo-res, hi-res and their double-resolution modes; composite NTSC, AppleWin, monochrome and CRT rendering ([compared](docs/graphics_modes_comparison.md)); Le Chat Mauve/Video-7 RGB, Videx Videoterm and UltraTerm, VidHD Super Hi-Res, E-Z Color; a 3D voxel view |
| **Sound** | Speaker, cassette, drive and printer sounds; stereo Mockingboard A/C, Sound II, the MEGA Audio's emulated Mockingboard and //c Mockingboard 4c, Phasor; the A.L.F. Apple Music II (three SN76489, nine voices in stereo); the Mountain Computer MusicSystem (sixteen digital voices); SSI263 and Echo+ TMS5220C speech, S.A.M. DAC and the MEGA Audio's four-DAC S.A.M., Ediciel Porte Parole (MEA8000 French speech) |
| **Storage** | Disk II, Sony 3½-inch, SmartPort, Liron, HDV, CFFA 2.0, CFFA3000, SuperDrive, DAN ][, Apple II SCSI Rev C, Floppy Emu; writable WOZ and MOOF captures; a host folder served as a ProDOS volume |
| **CP/M** | Five Z80 cards: Microsoft SoftCard, SoftCard II and Premium SoftCard //e, PCPI Applicard, ALS CP/M Card (CP/M Plus) |
| **Input and printing** | Mouse, paddles, gamepads, 4play, SNES MAX; serial and parallel cards feeding an ImageWriter II with PNG/PDF export |
| **Connections** | Uthernet I/II, FujiNet relay, TNFS; an ADTPro Server (Tools ▸ ADTPro Server, always in the menu) that copies disks with a real Apple II over a serial cable, Ethernet or the cassette sockets, or with the emulated one, serves two VSDrive volumes and can start ADTPro on an Apple II that has no disk — not yet tried on real hardware (desktop only; the browser has no host sockets) |
| **Development** | Memory viewers (up to eight: hex with banks and Apple text, or a code view that stays put), memory heatmap (every bank, AppleWin FT's), debugger with banks, symbols, conditional breakpoints and source correspondence, 6502/65C02 assembler, CPU profiling, OS-call trace, Disk II flux view, HGR/DHGR paint and sprite editors; the AY Keyboard, a piano and PT3 / VGM / YM player on the Mockingboard's sound chip |
| **State** | Rewind, snapshots and resumable sessions that rebuild the machine, its cards and its media |
| **Automation** | `pom2_headless`, a loopback [HTTP control API](docs/dev/ai-control-server.md#ai-control-server-aicontrolserver-security-http-threading), a [C++ SDK](docs/SDK.md); `pom2_cpm`, `pom2_dos33` and `pom2_prodos` to move files on and off disk images; `pom2_disk` to make a formatted empty disk, a disk that boots your own binary with no operating system, or a healthy copy of a damaged WOZ; `pom2_adt`, the same ADTPro server from the command line, for [disk transfers with a real Apple II over serial, Ethernet or cassette](docs/adt_server_plan.md#2-starting-the-apples-side) |

**Graphics and CP/M cards have a menu of their own.** **Devices → Graphics
cards** lists every RGB and video card this machine can take: each Le Chat
Mauve model (Féline, Eve, Video-7, RVB Graph, the //c adapter) as its own
entry, the Videx Videoterm and UltraTerm, the VidHD and the E-Z Color.
**Devices → Z80 / CP/M cards** does the same for the SoftCard, SoftCard II,
ALS CP/M Card, PCPI Applicard and the Premium SoftCard //e. Each row shows its
slot and a tick when it is fitted; greyed rows say why they do not fit. If
the slot a card needs already holds another card, POM2 asks which one to
replace. Fitting a card cold-boots the machine, as **Slot Configuration**'s
Apply does. The command palette finds the same choices: type `video7`,
`feline`, `cpm` or `softcard`.

Some cards expose a high-level service instead of running every original chip
or firmware. The [LLE/HLE matrix](docs/lle_vs_hle.md) gives each card's emulation
level, and the [user guide](docs/USER-GUIDE.md) covers compatibility, write-back
rules and setup.

## For Apple II developers

![POM2 running Dirt Bike on a PAL Apple //c, with the Memory Heatmap, stacked HGR pages in the Page Inspector, and the disk surface in the Disk Inspector](pic/POM2-heatmap.png)

POM2 is also a workbench for people who still write Apple II software. Turn
on **View → Advanced tools** first: on a new installation the Debugger, the
Watch window, the Memory Viewers, the Memory Heatmap, the Beam, Page and Disk
Inspectors and the **Basic Dev** layout are left out of the menus (an
installation that ran an earlier version keeps them; the command palette,
Ctrl+Shift+P, finds them either way).

- **Memory Heatmap** — every byte of every bank, lit as it is written, read
  or executed, with the I/O page, the zero page and the stack magnified a
  cell a byte. The idea and the look are fenarinarsa's, from
  [French Touch's AppleWin](https://github.com/Fr3nchT0uch/AppleWin/releases/tag/v1.29.15v100FT);
  POM2's is a rewrite made from reading his.
- **Debugger** — banks, breakpoints on the PC or on a read or a write (with
  a beam window, a value, a pass count), a Watch window, Step Back, cycle
  counts, your symbols and your source lines (cc65 and ACME). Right-click
  a line for **Assemble at** or **Edit instruction here**. Moving the pointer
  to another pane redirects keyboard navigation, including Page Up/Down,
  unless a text field, drag or popup has the input.
- **Beam Inspector** — the picture as the tube shows it right now, the mode
  and page of every line, the byte under the mouse. Select **Display + HBL**
  to inspect H0–64 and the two VBL lines on either side of the display.
  **Full VBL** covers V192–261 (NTSC) or V192–311 (PAL). Hover a swatch
  for the legend or right-click a cycle to run to it.
- **Memory Viewers** (Tools → Memory → Memory viewer, then **New Memory Viewer** for
  more — up to eight, each docked or tabbed where you like and back where it
  was at the next launch): hex in a fixed font with the bank of every row
  (`main:`, `aux0:`, `lc1:`, `rom0:`…), the Apple II text the bytes are, the
  CPU's view or one physical bank; the wheel moves by lines, a drag selects a
  range, a double-click follows a pointer (with back / forward), a byte is
  typed over in place. Or a **code view**: the Debugger's own listing, which
  stays where you put it while the Debugger follows the PC.
- **Page Inspector** (Tools) — the video pages live and read-only, two side
  by side: the page on screen and the page not displayed (where a
  double-buffered program draws its next frame), or any HGR, GR, DHGR, DLGR
  or TEXT page, with the byte under the mouse.
- **View → Layout** has a developer arrangement, **Basic Dev**; everyone
  docks the rest his own way. Choosing a layout keeps yours: **Previous
  layout** brings it back, and **Save current layout as…** adds your own
  arrangements to the list, kept from one launch to the next.
- **Cross-development from your IDE** — one command line restores a saved
  session (say, the moment part 4 of a demo has loaded), drops the part you
  just assembled over it and jumps to it, with your labels and source map in
  the Debugger:
  `POM2 --session-load part4.pom2session --session-reopen-disks --load PART5#066000 --run 6000`
  — `--session-reopen-disks` puts the rebuilt disk images back in their
  drives (a session records their paths; it can be saved without them), and
  the session brings your breakpoints and watches back with it.
  A session saved stopped (at a breakpoint, after a step) comes back
  stopped at that PC; add `--stop` to end any such line stopped, with the
  Debugger in front, instead of running.
  A part that lives in a bank names it the Debugger's way —
  `--load lc2:D000:part.bin` (Language Card bank 2), `--load aux0:2000:part.bin`
  — and goes there whatever is mapped, write-protected card included
  ([banks](docs/debugger-banks.md#loading-a-program-into-a-bank)).
  An open POM2 takes the same thing over HTTP (`POST /program/load`).
  See [the command line](docs/USER-GUIDE.md#command-line).
- **Quick save / quick load** — `Ctrl+Alt+Shift+1…9` saves a slot,
  `Ctrl+Alt+1…9` loads it, `Ctrl+Alt+0` undoes the load, `Ctrl+Alt+Shift+0`
  saves to a new file (also in File → Quick save / load and the Debugger's
  *Save state here*). The slots sit next to the session you opened, one set
  per project. See [Quick save](docs/USER-GUIDE.md#quick-save--quick-load).

Details: [the debugger guide](docs/debugger-banks.md).

## Bundled disks

[Play Dirt Bike](https://habib256.github.io/pom2/wasm/?preset=iic-pal&disk=bundled_disks/DIRTBIKE.dsk) ·
[Play ChromaBreak](https://habib256.github.io/pom2/wasm/?preset=iic-pal&disk=bundled_disks/CHROMABREAK.po) ·
[Play Micro-Sokoban](https://habib256.github.io/pom2/wasm/?preset=iic-pal&disk=bundled_disks/MICRO-SOKOBAN.dsk)

Right-click a disk to add it to **Favourites**. On desktop, choose **Use current screen as preview** to save a picture of the running program. Hover over the disk to see it again.

Ten disks are ready in **File → Disk Library**: the five below, plus the system disks POM2 ships — ProDOS 8 2.4.3, the DOS 3.3 System Master and ADTPro 2.1.0's ADTPRO and VDRIVE disks ([what each one is](packaging/disks/README.txt)):

| Disk | Try it for | Needs |
|---|---|---|
| [A2 File Cmd XL v1.0](https://github.com/habib256/tool4pom2/releases/tag/a2filecmd-1.0) | A ProDOS file manager on a 32 MB hard-disk image | //e with 128 KB; HDV or SmartPort bay |
| [DIX-fix](https://github.com/Fr3nchT0uch/DIX/) | French Touch's demo anthology | PAL machine with 128 KB, Mockingboard and a 3½-inch bay |
| [Dirtbike 1.1](https://github.com/habib256/pom2games/releases/tag/dirtbike-1.1) | A motocross time trial across 30 tracks | ][+ or later with 48 KB |
| [ChromaBreak 1.1](https://github.com/habib256/pom2games/releases/tag/chromabreak-1.1) | A colourful brick-breaking game | Enhanced //e or //c with 128 KB |
| [Micro-Sokoban 1.3](https://github.com/habib256/pom2games/releases/tag/micro-sokoban-1.3) | A small puzzle with many crates to move | ][+ or later |

[Disk setup and sources](packaging/disks/README.txt) ·
[SHA-256 checksums](packaging/disks/SHA256SUMS.txt)

## Handy controls

To play without a controller, enable **Keyboard joystick (arrows, X/Z)**
in the **Joystick** panel. Arrows control movement, **X** is fire 1 and
**Z** fire 2. These keys then stop typing into the Apple II; turn the option
off to type them again. Menus and text fields keep their normal keyboard
controls. The choice is remembered between launches.

With no game controller plugged in, the **mouse buttons are the fire
buttons**: click on the Apple II screen and the left button presses PB0
(fire 1 / button 0), the right one PB1. A press only counts if it starts on
the screen, so clicking a panel never fires. Set it in **Machine → Mouse
buttons = fire buttons** or in the **Joystick** panel: **Off**, **Auto**
(the default: only while no controller is plugged in) or **On**, and which
mouse button (left, right, middle or none) feeds PB0, PB1 and PB2. While a
program has switched an emulated mouse on, or the pointer is captured
(Ctrl+Alt+G), the clicks belong to that mouse instead. The middle button
stays the capture toggle while a Mouse Card is plugged in. **Machine → Mouse
drives paddles 0/1** adds the pointer's position as paddles 0 and 1.

For two-player joystick games, choose **Second joystick → Automatic (another
controller)** in the same panel, or select a controller explicitly. Each pad
then controls one player, with A/B as fire. Set it back to **Off (use first pad's sources)**
to use both sticks of one controller again.

Each paddle's **Mode** can also be **Velocity (hold position)**, with adjustable
speed and a **Centre** button, or **Absolute (throttle)** for a throttle axis
or trigger. The default remains **Joystick**.

For compatible games such as **Wavy Navy**, choose **Sirius Joyport → Atari:
left socket**, then select Joyport in the game. A/B fires; stick or D-pad
moves. The optional second controller uses the right socket. On IIe, enable
after boot to avoid its self-test. [Scope and validation](docs/hardware/sirius-joyport.md).

| Key | Action |
|---|---|
| **F1** | Contextual shortcut help (game menu in fullscreen) |
| **F2** | Change a floppy disk without rebooting, including in fullscreen |
| **F3** | Pause or resume emulation |
| **F4** | Switch between 1× and the last non-normal speed |
| **F5** | Run to cursor in the focused desktop debugger |
| **F6** (hold) | Rewind (enable Record in Machine → Rewind first) |
| **F7 / F8** | Step one instruction / step over in the focused debugger |
| **F9** | Save a screenshot |
| **F10** or **Ctrl+Alt+F** | Toggle fullscreen |
| **F11 / F12** | Soft reset (Ctrl-Reset) / hard reset |
| **Left / right Alt** | Open-Apple / Solid-Apple |
| **Ctrl+Alt+G** or middle click | Capture or release the mouse for a Mouse Card |
| **Two-finger pinch** (touchpad, touch screen) or **Ctrl+wheel** (**Cmd+wheel** on a Mac) | Zoom the view under the fingers: memory heatmap, Paint and sprite editors, Beam Inspector, printer paper, 3D view. Fingers apart zoom in; View → Interface → **Reverse the pinch direction** flips it |
| **Ctrl+Shift+P** | Open the command palette |
| **Ctrl+V** | Paste text into the Apple II |

In fullscreen, **F1** opens the game menu and **Shift+F2** the on-screen keyboard.
The [user guide](docs/USER-GUIDE.md#fullscreen-evenings) lists the controls
available during play and inside the menu.

## Build it

On Linux or macOS, with Git and a C++17 compiler (`setup_imgui.sh` installs CMake
and GLFW through your package manager, and fetches the pinned Dear ImGui):

```bash
git clone https://github.com/habib256/pom2.git
cd pom2
./setup_imgui.sh
python3 tools/fetch_test_media.py   # ROMs + test disks, from archive.org
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 3
./build/POM2
```

The repository carries no copyrighted ROM or third-party disk image.
`tools/fetch_test_media.py` downloads the ROMs and the disks the tests use from
POM2's [test-media archive](https://archive.org/details/pom2_media_20261119_1827),
checking every file against `tools/test_media.sha256`. Skip it and the first
launch offers the ROM download instead.

The same build makes `build/pom2_headless`, the machine without a window: it
boots a disk and serves the Super Serial Card over telnet, and can capture the
screen, type at given moments and plug a SoftCard, ALS or SoftCard II card
(`--softcard`, `--als`, `--softcard2`) to test CP/M programs. `--help` lists the
options.

The console prints the version, the machine, the mounted media and anything
wrong. `POM2_LOG=debug ./build/POM2` adds the detail (which ROM was found
where, audio buffers, resets).

[Windows, Raspberry Pi and WebAssembly instructions](docs/USER-GUIDE.md#build-from-source)

## Documentation

- **Using POM2:** [user guide](docs/USER-GUIDE.md) ·
  [command line](docs/USER-GUIDE.md#command-line) ·
  [debugger](docs/debugger-banks.md) ·
  [sessions](docs/session-format.md)
- **How it works:** [developer reference](DEV.md) ·
  [LLE/HLE matrix](docs/lle_vs_hle.md) ·
  [parity dashboard](docs/audits/emulation-parity.md) ·
  [all documentation](docs/README.md)
- **Taking part:** [report an issue](https://github.com/habib256/pom2/issues) ·
  [tests and contributing](CONTRIBUTING.md) ·
  [security reports](SECURITY.md) ·
  [changelog](CHANGELOG.md)

## Credits and license

POM2 is by Arnaud Verhille and is released under the [GPL-3.0](LICENSE). It draws
on MAME, AppleWin, OpenEmulator and MicroM8 hardware and video work; the Monitor
II and Disk II artwork is based on [sscanf/apple2e-emulator](pic/retro/). The
Ediciel Porte Parole speech card runs Sébastien Pourcel's
[PorteParole-MEA8000](https://github.com/mocheez13/PorteParole-MEA8000). French
Touch and other Apple II authors made the included demos, games and tools. Full
licenses and notices are in [THIRD-PARTY.md](THIRD-PARTY.md).

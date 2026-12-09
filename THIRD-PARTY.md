# Third-party code, assets and dumps in POM2

POM2 itself is GPL-3.0-or-later (`LICENSE`). Everything below is what it
carries from elsewhere — in the source tree, in the packages, or fetched at
build/test time — with the licence it came under and where in this tree it
lives. If something is missing from this file, that is a bug: report it.

## Code ported into POM2's sources

Every port cites its upstream file and line range in a comment at the point
of use; these are the projects, not the individual files.

| Upstream | Licence | What POM2 took |
|---|---|---|
| [MAME](https://github.com/mamedev/mame) | GPL-2.0-or-later | The hardware models: 6502/65C02 timing, Disk II LSS and flux (`wozfdc`), IWM, 6522 VIA, AY-3-8910, SSI263, Mockingboard and Phasor, Z80 core, SoftCard, CFFA/ATA, Uthernet I CS8900A (itself from Spiro Trikaliotis' VICE model), 2IMG, TransWarp register semantics, the Apple II reset architecture. GPL-2.0-or-later upgrades to POM2's GPL-3.0 without friction. |
| MAME `samples/floppy` | BSD-3-Clause | The floppy mechanical sound samples, `roms/floppy_samples/` (see its `README.txt`). |
| [ImageWriter-Sounds](https://github.com/BleuLlama/ImageWriterIISimulator) © Scott Lawrence | CC BY 4.0 | 21 recordings of a real ImageWriter II, unmodified, in `roms/printer_samples/` (see its `README.txt`): the head per print quality, line and page feeds, paper tear, power switch. Not under POM2's GPL. |
| [AppleWin](https://github.com/AppleWin/AppleWin) | GPL-2.0-or-later | The Uthernet II / W5100 model, the AppleWin-HLE mouse card, the NTSC IIR-LUT colour path, the SSI263 phoneme PCM (`Ssi263PhonemeData`, which AppleWin ships under LGPL — compatible), the SSI263 parameter-ROM synthesiser (`Ssi263Native`, ported from `SSI263Synth.cpp` @ `3f2fe6612d`, © 2026 Henri Asseily — its parameter ROM is NOT embedded, it is read from `roms/ssi263a.bin`), the SY6551/SSC status semantics. |
| [OpenEmulator](https://github.com/openemulator/openemulator) | GPL | The composite NTSC demodulation shader (`NtscPostProcessor`, `OpenGLShader`), ported and documented as such. |
| [apple2js](https://github.com/whscullin/apple2js) | MIT | The 256-byte Disk II P6 sequencer table (`DiskIICard`, `SEQUENCER_ROM_16`) used as the embedded default when no `diskii_p6.rom` dump is present. |
| [Appletini ONE](https://github.com/hasseily/appletini-one) © Henri Asseily | GPL-3.0 | The origin of AppleWin's SSI263 synthesiser that `Ssi263Native` ports (read at `d225b751`), and the source of the SSI-263A parameter-ROM identity (CRC32 `CC0A72EE`) POM2 checks a user's dump against. No file of it is copied. |
| [PorteParole-MEA8000](https://github.com/mocheez13/PorteParole-MEA8000) © Sébastien Pourcel (GitHub `mocheez13`) | GPL-2.0-or-later | His Ediciel Porte Parole + Philips MEA8000 emulation (written for an AppleWin fork, checked against a real card), imported **unchanged** at `0984c9ef` into `third_party/porteparole-mea8000/` — its portable MEA8000 engine is compiled directly through POM2’s adapter (`Mea8000`); `PorteParoleCard` supplies POM2 bus/audio integration ([CARDS-015](docs/backlog/cards.md#cards-015)). GPL-2.0-or-later upgrades to POM2's GPL-3.0. |
| POM1 (the author's own) | GPL-3.0 | The HGR/DHGR paint and sprite editors, shared verbatim with POM1. |
| [MicroM8](https://paleotronic.com/software/microm8/) | *inspiration only* | The 3D voxel view and the rewind ring are POM2's own code, modelled on MicroM8's ideas; nothing was copied. |

## Libraries bundled in the tree or in the packages

| Library | Licence | Where |
|---|---|---|
| [Dear ImGui](https://github.com/ocornut/imgui) `docking` branch, commit `b334d19` (1.92.9) | MIT | Fetched at build time by `setup_imgui.sh` / `tools/fetch_imgui_pinned.sh` (`imgui_pin.env`); compiled into every binary. |
| [IconFontCppHeaders](https://github.com/juliettef/IconFontCppHeaders) | zlib | `src/IconsFontAwesome6.h`, the icon code-point header. |
| [miniaudio](https://miniaud.io/) 0.11.25 | MIT-0 / public domain (dual) | `src/third_party/miniaudio.h` — the audio output device. |
| [stb_image_write](https://github.com/nothings/stb) 1.16 | MIT / public domain (dual) | `src/stb_image_write.h` — PNG export. |
| [stb_image](https://github.com/nothings/stb) 2.30 | MIT / public domain (dual) | `src/stb_image.h` — PNG/JPEG loading (artwork, photos, Paint import, print history). |
| [stb_vorbis](https://github.com/nothings/stb) 1.22 | MIT / public domain (dual) | `src/third_party/stb_vorbis.c` — Ogg Vorbis decoding, compiled into `AudioDevice.cpp` as miniaudio's Vorbis backend. |
| [LZMA SDK](https://www.7-zip.org/sdk.html) (7-Zip 24.09, Igor Pavlov) | Public domain (each file says so; `License.txt` beside them covers the rest of 7-Zip, which is not here) | `src/third_party/lzma/` — the 7z decoder (LZMA, LZMA2, PPMd, branch filters), unchanged, its names prefixed `pom2_lzma_`; provenance and checksum in its `POM2_VENDOR.md`. Opens `.7z` disks on the desktop and in the libretro core. |
| [GLFW](https://www.glfw.org/) 3.3+ | zlib | System package or vcpkg; linked into the desktop binaries, bundled in the AppImages. |
| [libslirp](https://gitlab.freedesktop.org/slirp/libslirp) | BSD-3-Clause | Optional user-mode NAT for the Uthernet I and the Uthernet II raw modes; built into the aarch64, Raspberry Pi and Pi 400 AppImages only (see README § *Ethernet, per platform*). |
| [Emscripten](https://emscripten.org/) 6.0.9 runtime | MIT / Expat | The JavaScript glue and the `.wasm` of the browser build. |

## Fonts (shipped in `fonts/`)

| Font | Licence | File |
|---|---|---|
| DejaVu Sans | Bitstream Vera licence + public-domain DejaVu changes (`fonts/LICENSE-DejaVu.txt`) | `fonts/DejaVuSans.ttf` |
| Font Awesome Free 6, Solid | SIL OFL 1.1 for the font file, CC BY 4.0 for the icon designs, MIT for the CSS (`fonts/LICENSE-FontAwesome.txt`) | `fonts/fa-solid-900.ttf` |

The licence files ship next to the fonts in every package (`packaging/bundle.manifest` bundles `fonts/` whole).

## Photographs

The packages carry the whole `pic/` folder (`dir pic` in
`packaging/bundle.manifest`, the maintainer's call of 2026-10-29). Its
photographs — `pic/Apple_II_plus.jpg` (About), `pic/Keyboard_AppleIIe.jpeg`
and `pic/Keyboard_AppleIIc.png` (the clickable keyboards), the drive and
printer photos — are the author's own, as he stated on 2026-10-29 during the
copyright cleanup. The one scan that was not (the cover of Apple's *DOS 3.3
Basics* manual) stayed out of the tree. The keyboard's right-arrow legend was
corrected with an image-generation edit in October 2026; the image
dimensions and hotspot coordinates are unchanged.

`pic/Le Chat Mauve - Logo 3.jpg` is not his: it is the company's own
artwork (its cat), kept for the Le Chat Mauve credit. The two logos, the
retro illustrations and `pic/credits/` are described below.

## Pictures in Help ▸ Thank you (`pic/credits/`)

Each is credited in the window under the picture; `pic/credits/README.txt`
has the links and what was done to each. Prepared for the window's black
background: objects and logos cut out on transparency, photographs cropped,
resized and lightly level-corrected; nothing redrawn. The FujiNet logo is
drawn white, and the Le Chat Mauve cat has a thin lilac line around it so its
black outlines stay visible.

| File | Licence | Author / source |
|---|---|---|
| `woz_1983.jpg` | CC BY 2.0 | Alan Light, Wikimedia Commons `File:Steve_Wozniak,_1983.jpg` |
| `disk_ii_card.png` | CC BY-SA 4.0 | Erkaha, Commons `File:Interface_Card_-_Disk_II_Interface_Apple2.jpg` |
| `apple_iic.png` | CC0 1.0 | Benoît Prieur, Commons `File:Apple_Museum_(Prague)_Apple_IIc_(1984).jpg` |
| `mos_6502.png` | CC BY-SA 3.0 | Dirk Oppelt, Commons `File:MOS_6502AD_4585_top.jpg` |
| `apple_1.jpg` | CC BY-SA 4.0 | The wub, Commons `File:Apple-1,_1976,_Computer_History_Museum.jpg` |
| `mockingboard_v1.png` | Public domain | Reinraum, Commons `File:Mockingboard_V1.jpg` |
| `mame_logo.png` | CC0 1.0 | MAME's documentation, `docs/source/images/MAMElogo.svg`; MAME is a registered trademark |
| `applewin_logo.png` | GPL-2.0 | AppleWin, `resource/ApplewinLogo.bmp` |
| `fujinet_logo.png` | GPL-3.0 | FujiNet firmware, `data/webui/template/www/logo.svg` |
| `adtpro_logo.png` | GPL-2.0-or-later | ADTPro 2.1.0's client, its start screen (`ADTPRO-2.1.0.DSK` booted in POM2, the text screen's pixels) |
| `jim_sather.jpg` | used in POM2's credits with the owner's permission; rights remain with the artist | an illustration by the artist Khaibitgfx, supplied by POM2's author; cropped only |
| `le_chat_mauve.png` | Le Chat Mauve's | the company's cat, from `pic/Le Chat Mauve - Logo 3.jpg`; credited to them in the window |
| `disk_ii_art.png` | MIT | from `pic/retro/` (below) |
| `imagewriter_ii.png` | [CC BY-SA 3.0](https://creativecommons.org/licenses/by-sa/3.0/) | Museum Rotterdam (inventory 78017-B), Commons `File:Printer_behorend_bij_Apple_Macintosh_Plus_computer,_objectnr_78017-B.JPG`; cut out from its black background and reduced |
| `iic_at_home.jpg`, `disk_ii_system_master.png` | the author's | from his photographs in `pic/` |

## Retro monitor and drive illustrations

`pic/retro/` ships the Monitor II/Disk II artwork derived from
Oscar Casamitjana's apple2e-emulator at commit
`dd1c57a24e35d179726a51401581d3f313fd3793`, with its
[MIT license](pic/retro/LICENSE), [attribution/adaptation notice](pic/retro/NOTICE.txt)
and editable SVG sources. The notice also describes POM2's Apple 3.5,
Disk //c and hard-disk front illustrations and reuse of the MIT rainbow
geometry. Their reference photographs are not distributed in this directory.

## Test-time downloads (never shipped)

| Corpus | Licence | Use |
|---|---|---|
| [Tom Harte ProcessorTests](https://github.com/SingleStepTests/ProcessorTests) | MIT | The 6502 / 65C02 per-opcode oracle, a curated subset fetched at configure time (`tests/tomharte_*.manifest`). |
| Klaus Dormann's 6502 functional tests | GPL-3.0 | The CPU functional suite, fetched at test time. |
| zexall / zexdoc | GPL | The Z80 exerciser, fetched at test time. |
| [DIX](https://github.com/Fr3nchT0uch/DIX/) (French Touch) | GPL-3.0 | `disks_3.5/DIX.po`, the priority benchmark. Sources published by the authors. |

## Bundled disks (`bundled_disks/`)

| Disk | Licence | Source |
|---|---|---|
| A2FC XL v1.0 (6502 edition) | GPL-3.0 | [A2FileCommander](https://github.com/habib256/a2filecmd/releases/tag/v1.0) |
| DIX-fix | GPL-3.0 | [French Touch DIX](https://github.com/Fr3nchT0uch/DIX/); reproduced with `tools/make_dix_fix.py`. Browser default disk. |
| Dirtbike 1.1 | GPL-3.0 | [POM2 games](https://github.com/habib256/pom2games/releases/tag/dirtbike-1.1) |
| ChromaBreak 1.1 | GPL-3.0 | [POM2 games](https://github.com/habib256/pom2games/releases/tag/chromabreak-1.1) |
| Micro-Sokoban 1.3 | GPL-3.0 | [POM2 games](https://github.com/habib256/pom2games/releases/tag/micro-sokoban-1.3) |
| ProDOS 8 2.4.3 (`ProDOS_2_4_3.po`) | freely distributed by its author; built on Apple's ProDOS | John Brooks, [prodos8.com](https://prodos8.com/releases/prodos-243/); the copy AppleWin distributes (commit `d3c98bae`) |
| DOS 3.3 System Master, 1983 (`DOS33-System-Master-680-0210-A.dsk`) | Apple's; shipped on the maintainer's decision (2026-12-08) | the copy AppleWin distributes (commit `d3c98bae`) |
| ADTPro 2.1.0 disks (`ADTPRO-2.1.0.DSK`, `.PO`, `VDRIVE-2.1.0.DSK`) | GPL-2.0-or-later; ProDOS on them as above | [ADTPro 2.1.0](https://github.com/ADTPro/adtpro/releases/tag/v_2_1_0), `disks/` |

## ADTPro files (`adtpro/`)

ADTPro 2.1.0's Speediboot files, unmodified, from `lib/ADTPro-2.1.0.jar`
(`org/adtpro/resources/`): the Monitor loader `grub2.dmp`, the client
`adtpro.raw`, the VSDrive driver `vsdrive_speed.raw`, `BSpeed.raw` (BASIC.SYSTEM)
and `PDSpeed.raw` (ProDOS 8 2.4.2); and, from the same folder of the same
jar, its audio-bootstrap files, read by the Apple's Monitor from its cassette
input: `PD.raw` (ProDOS 8 2.4.2), `adtproaud.raw` and `adtproeth.raw` (the
cassette and Ethernet clients). GPL-2.0-or-later, licence in
`adtpro/LICENSE-ADTPro.txt`, sources at the
[v_2_1_0 tag](https://github.com/ADTPro/adtpro/tree/v_2_1_0). The ADTPro Server
(Tools ▸ ADTPro Server) sends them to an Apple II that starts with no disk.

The shipped README records machine requirements and source links; SHA256SUMS
records the pristine images. User disk libraries remain excluded.

## ROM dumps and system software (shipped in `roms/`)

POM2 ships firmware dumps so that a package boots as downloaded, the way
established Apple II emulators do. That is a practice, not a licence: none of
the rights holders below has granted permission, and a redistributor who needs
one has to obtain it. The decision (2026-09-05, [`docs/backlog/release.md` § G1](docs/backlog/release.md#g1)) is to keep the
dumps and say so plainly.

| Dump | Rights holder | Notes |
|---|---|---|
| `apple2o.rom`, `apple2p.rom`, `apple2.rom`, `apple2e.rom`, `apple2e_unenh.rom`, `apple2c-16K.rom`, `apple2c-32Kv0.rom`, `apple2cp.rom`, `3420033a.256`, `a2c.128` | Apple Computer, Inc. | System firmware for every profile. |
| `apple2_char.rom`, `apple2e_char*.rom` (fifteen character generators, incl. the French, German, UK and Canadian variants and the French Touch block-ASCII set) | Apple Computer, Inc. (the block-ASCII set: French Touch) | Character generators. |
| `disk2.rom`, `disk2_13.rom`, `diskii_p6.rom`, `diskii_p6_13.rom` | Apple Computer, Inc. | Disk II boot PROM and P6 sequencer, 16- and 13-sector. |
| `mouse_341-0269.bin`, `mouse_341-0270-c.bin` | Apple Computer, Inc. | Mouse Card MCU and EPROM. |
| `ssc_341-0065-a.bin` | Apple Computer, Inc. | Super Serial Card EPROM (341-0065-A). |
| `341-0358-A.bin` | Apple Computer, Inc. | Apple II Workstation Card firmware. |
| `341-0438-a.bin`, `342-0274-a.e9`, `342-0326-a.f12` | Apple Computer, Inc. | //c-class and peripheral firmware. |
| `liron.rom` | Apple Computer, Inc. | Liron (UniDisk 3.5 interface card) EPROM, from the public BMOW/Yellowstone dump. |
| `cffa20ee02.bin`, `cffa20eec02.bin` | R&D Automation (Rich Dreher) | CFFA 2.0 firmware, distributed by its author on his site; no written permission on record here. |
| `grappler_plus.bin` | Orange Micro, Inc. (defunct) | Grappler+ EPROM; no permission on record. |
| `grappler_eps-1.bin` | Orange Micro, Inc. (defunct) | Original Grappler (1981) EPROM, from MAME's a2grappler set; no permission on record. |
| `341-0057.bin` | Apple Computer, Inc. | Apple II Parallel Interface Card PROM. |
| `thunderclock_u9_v1.3.bin` | Thunderware, Inc. (defunct) | ThunderClock+ EPROM; no permission on record. |
| `ae_transwarp_1.4.bin` | Applied Engineering (defunct) | TransWarp boot firmware (MAME `warprom`); no permission on record. |
| `Videx Lower Case Chip ROM.bin` | Videx, Inc. | Lower-case character chip; no permission on record. |
| `videx_videoterm_v24_60hz.bin`, `videx_videoterm_v24_50hz.bin`, `videx_videoterm_char_normal.bin`, `videx_videoterm_char_inverse.bin` | Videx, Inc. | Videoterm firmware v2.4 (both CRTC tables) and character generators, from MAME's `a2vidtrm` set; no permission on record. |

Apple system software on disk (the DOS 3.x masters, `AppleShare IIe
Workstation.po`, Apple Présente //c) sits in the repository under
`disks_5.4/` and `disks_3.5/`, which no package ships (`deny` list in
`packaging/bundle.manifest`). Commercial titles were removed from the working
tree on 2026-09-05; they remain in the git history, which
[`docs/backlog/release.md` § G1](docs/backlog/release.md#g1)
records as an open decision.

## MAME TMS5220C synthesis core and coefficient ROM

`src/Tms5220.cpp`, `src/Tms5220.h` and `src/Tms5220Tables.h` adapt
MAME's `src/devices/sound/tms5220.cpp`, `tms5220.h` and `tms5110r.hxx`,
revision `d404316732fb5970cc0170aefc69ef1a85e14fce` (retrieved 2026-10-18).
These components are BSD-3-Clause; the other MAME-derived models keep their
existing individual licenses. POM2 removes the unrelated device framework
and VSM wiring, retaining the TMS5220C LPC interpolation, lattice, chirp/noise
and DAC path used by the Echo+ board. Card bus mapping follows
`src/devices/bus/a2bus/a2mockingboard.cpp` at the same revision.

```text
Copyright (c) Frank Palazzolo, Aaron Giles, Jonathan Gevaryahu,
Raphael Nabet, Couriersud and Michael Zapf.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.
3. Neither the name of the copyright holder nor the names of its contributors
   may be used to endorse or promote products derived from this software
   without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

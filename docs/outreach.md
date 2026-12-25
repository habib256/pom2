# Making POM2 known

Where to present POM2, what to say, and how to stay welcome. Facts dated
2026-12-17 unless marked otherwise.

## The rules

1. **One thread per place**, updated for each minor version (1.4, 1.5), never
   for a fix. **Stay for the answers**; bugs go to
   [GitHub issues](https://github.com/habib256/pom2/issues).
2. **Show before describing**: the [browser version](https://habib256.github.io/pom2/wasm/)
   or a clip of 20 seconds at most. **One use per post** (player, developer,
   PAL owner): pick one text below.
3. **Read the place first**: fill the sheet (§ Before a new place). Without
   enough evidence, observe; do not post.
4. **Say in the first lines** that you are the author and that POM2 is
   developed with AI assistance, and what is human (the decisions, the
   measurements, the checks against real machines).
5. **Write forum posts and replies yourself.** Never paste generated text:
   Applefritter's [AUP](https://www.applefritter.com/aup) forbids it, and it
   is what irritated system-cfg.
6. **Claim only what a reader can check** (table below). Never run down
   another emulator.
7. **Never ask anyone to defend POM2 in public.** A silence is neither
   rejection nor hidden approval. A criticism of AI is a legitimate reply,
   answered on facts; a personal attack is not argued: note it, and use the
   place's moderation if the author decides to.
8. **The demoscene is not an audience for AI-made work** (owner's decision,
   2026-12-17): there the method is judged with the work
   ([Revision 2026](https://2026.revision-party.net/competitions/general-rules)
   excludes generated content). POM2 is a tool; demo coders who already use it
   are reached one by one.

## Who comes, and from where

- **Downloads:** 100 to 250 per weekly release, **Windows about half**, then
  Linux, macOS, the Raspberry Pi builds, the web zip; the RetroArch core 15-30.
- **Visitors** (GitHub, 14 days): search engines, then **emulation news
  sites (emu-france, EmuCR)**, which republish every release unasked. None
  came from Applefritter or Reddit.
- **Those who write back** are developers and owners of real machines; a PAL
  demo group develops its productions in POM2.

**So the most-read text about POM2 is the release page and the repository
description**, which the news sites copy. Make their first line say what is
distinctive.

## The audiences

| Audience | What POM2 offers them | Where | Stance on AI |
|---|---|---|---|
| Emulation news readers, RetroArch users (**priority**) | Browser demo, Windows zip, RetroArch core | emu-france, EmuCR, Emulation General Wiki, libretro | Rarely discussed |
| **PAL and French users** (POM2's own audience) | PAL //e and //c, Le Chat Mauve, French Touch demos in the browser | system-cfg, emu-france; silicium.org | Divided but open on system-cfg; silicium.org walls out AI scrapers |
| 6502 developers | Breakpoints by bank, Step Back, Beam Inspector, cc65 / ACME symbols, `pom2_headless` | comp.sys.apple2, system-cfg, GitHub | Not discussed |
| English-speaking owners and old users | Every model to the //c Plus, WOZ disks | Applefritter, r/apple2, Facebook, KansasFest | High cost on Applefritter |
| Preservationists | WOZ at flux level, Disk Inspector | Around WOZ and Applesauce | Unknown; claim titles, never "all" |
| Teachers | Nothing to install, the Basic profile | The author's own network | Unknown |

Lead with what only POM2 has together: the PAL machines with Le Chat Mauve,
every model in one program, the debugger, claims graded by evidence. Do not
claim "the most accurate": AppleWin, MAME, Virtual ][, Apple2TS, apple2js
and microM8 each serve their users well.

## Where

| Place | Decision | Why |
|---|---|---|
| Release page and repository description | **Write them for a stranger**: first line, one picture | News sites copy them |
| [Emulation General Wiki, Apple II](https://emulation.gametechwiki.com/index.php/Apple_II) | **Add POM2** to the PC table (II to //c Plus: yes; IIGS: no) | Not listed; read by people choosing |
| RetroArch ([PR #2223](https://github.com/libretro/libretro-super/pull/2223)) | Core info merged 2026-12-13; wait for libretro's build, then the docs page ([RELEASE-016](backlog/release.md)) | Until then, send users to the [libretro release](https://github.com/habib256/pom2/releases/tag/libretro-v1.3.4); do not claim Batocera, Recalbox, RetroPie or EmuDeck |
| emu-france, EmuCR | Nothing to send | They post releases by themselves |
| French Touch's [DIX page](http://fr3nch.t0uch.free.fr/DIX/DIX.html) | Nothing to do: it links POM2 | Keep DIX running well |
| [system-cfg](https://forum.system-cfg.com/), *Émulateurs et utilitaires* | **Recommended next post, if the owner chooses**: one thread in French, AI and the human part stated first, the PAL machines, Le Chat Mauve and DIX in the browser, every reply in his own words. **Not the calibration disk**: no public post offers it until the owner says so | AI-assisted emulators checked on real machines got 13-46 replies there; friction only over pasted generated text and floods of AI ports |
| Applefritter | **On watch**: answer a technical question only, in your own words, no request for support | The A2FileCmd thread turned personal; the POM2 1.0 thread had no reply; AUP forbids generated messages |
| comp.sys.apple2 (Usenet, [csiph](https://csiph.com/group/comp.sys.apple2); Google Groups frozen since 2024) | Later, if at all: plain text for developers | About seven threads in two months, one to six replies |
| r/apple2, silicium.org, Facebook groups, Discord ([Retro Gaming Network](https://discord.gg/A98SXF4tzG), [Apple 77](https://discord.gg/pXVANAj)) | The author reads them first; on Discord, answer questions, no announcement | Unread: closed to tools or behind an account |
| [Call-A.P.P.L.E.](https://www.callapple.org/), [Juiced.GS](https://juiced.gs/), [Indie Retro News](https://www.indieretronews.com/) | One article at a time, never the same text to two; Indie Retro News for a minor version only | Call-A.P.P.L.E. published one, AI stated |
| Demo authors, crackers, preservationists | Write only with something useful to them, such as a reproducible result on their title; ask before publishing a video of their work, credit them | — |

## Before a new place

Answer, with the link and the date: who speaks and who only reads; what the
place values; its written rules and what it does with them; earlier cases
(welcome, criticism, silence); what speaking costs, for the author and for
those who would reply; what is presented (a work, its code, a tool) and what
the place thinks of AI in each; how sure these answers are, and what would
make us stop. Do not generalise from the loudest voices.

Feedback: keep apart questions, named tries, corrections and attacks, and
public from private. Use only private feedback given freely; never name or
quote anyone without permission.

## Next steps

1. Done 2026-12-18: the repository description and the first lines of the
   v1.3.3 notes, rewritten for a stranger. The next notes open the same way
   (CLAUDE.md, § Version string locations).
2. Add the row to the Emulation General Wiki.
3. The system-cfg thread, if the owner chooses it.
4. Record the traffic every two weeks (GitHub forgets it after 14 days):
   `gh api repos/habib256/pom2/traffic/popular/referrers` and the download
   counts, one line in § Log.

## What can be claimed

| Claim | Where a reader checks it |
|---|---|
| Runs in the browser, nothing to install | [the demo](https://habib256.github.io/pom2/wasm/) |
| Every Apple II from the 1977 ][ to the //c Plus, NTSC and PAL | [README](../README.md) |
| Linux, macOS, Windows, Raspberry Pi, browser, RetroArch core | [releases](https://github.com/habib256/pom2/releases) |
| WOZ disks at flux level, copy-protected ones included | [recorded runs](audits/protected-disks-2026-10-12.md): say which titles, never "all" |
| PAL demos with mid-line effects | [DIX](https://github.com/Fr3nchT0uch/DIX/), by French Touch, [the benchmark](test_corpus.md) |
| Bank-aware debugger, Step Back, Beam Inspector, flux view | [debugger guide](debugger-banks.md) |
| Scriptable: headless runner, HTTP control API, C++ SDK | [user guide](USER-GUIDE.md#command-line), [SDK](SDK.md) |
| Hardware claims graded by evidence in the source | [README](../README.md#why-pom2) |
| Free software, GPL-3.0 | [LICENSE](../LICENSE) |

Firmware: a desktop package ships no Apple ROM and offers to download them at
the first launch. Say so before someone asks.

## Ready-to-use texts

Adapt the first line to the place. Replace the version before posting.

**Players** (r/apple2, Indie Retro News)

> **POM2: an Apple II in your browser**
>
> I write POM2, a free Apple II emulator (GPL-3.0). The browser version starts
> on a PAL Apple //c with a Mockingboard and French Touch's DIX demo disk. Drop
> a disk image on the page to play your own:
> https://habib256.github.io/pom2/wasm/
>
> There are desktop versions for Linux, macOS, Windows and Raspberry Pi, and a
> RetroArch core: https://github.com/habib256/pom2/releases
>
> If a disk does not start, tell me which one.

**Developers** (comp.sys.apple2, GitHub)

> **POM2 1.3.4, an Apple II emulator with a debugger for 6502 work**
>
> I am the author. POM2 emulates the Apple ][ to the //c Plus, NTSC and PAL.
> For development it has:
>
> - breakpoints on the PC, a read or a write, by memory bank, with conditions;
> - Step Back and Run Back;
> - a Beam Inspector: the mode, address and byte behind each point of the screen;
> - cc65 and ACME symbols and source correspondence, and a profiler;
> - a headless runner whose exit status is your test's result.
>
> GPL-3.0, Linux, macOS and Windows: https://github.com/habib256/pom2

**Thread update** (an existing thread, not on Applefritter)

> POM2 x.y is out. The change you are most likely to notice: [one sentence].
> Try it in the browser: https://habib256.github.io/pom2/wasm/
> Notes: https://github.com/habib256/pom2/releases/latest

## Material and publication checklist

Use the official POM2 icon in every branded video, thumbnail and screenshot.
The master is [packaging/POM2.svg](../packaging/POM2.svg). For a 1080p
frame, render it with `rsvg-convert -w 96 -h 96 packaging/POM2.svg > POM2.png`
and composite it at (64, 32) with transparency. Keep the apple, lettering
and badge together. The five coloured bars in the first draft were a mistake.

- [x] First cuts of DIX, a protected WOZ boot and a debugger walkthrough
- [x] Two screenshots and two English introductions (50 and 150 words)
- [ ] Review the cuts and confirm permission to publish DIX and Bandits footage
- [ ] The browser demo tried on the day of the post

## First video series — 2026-12-12

Seven drafts are on the production Mac in `~/Desktop/POM2 - YouTube/`.
The three videos and `Bandits-Retro.png` now use the official icon.
Nothing was uploaded to YouTube Studio or posted elsewhere. Keep the log
below for actual posts.

| File | Edit |
|---|---|
| `01-DIX-PAL.mp4` | 90 seconds at 50 fps. Eight chapters from [DIX by French Touch](https://github.com/Fr3nchT0uch/DIX/) with the music recorded during each performance. |
| `02-Bandits-WOZ.mp4` | 30 fps. Bandits (Sirius Software, 1982) beside Disk Inspector. Follow the red head marker and blue read trail, then see the title and game. The two views come from separate runs edited at different speeds. |
| `03-Beam-Step-Back.mp4` | 30 fps. Bandits in the monitor frame, Beam Inspector at 6 s, Step Back at 11 s, back to the game at 17 s. |
| `Bandits-Retro.png` | A frame from the third edit with the [monitor bezel](../pic/retro/monitor/monitor2.png) and captions. |
| `Beam-Inspector-Step-Back.png` | POM2 window with both panels visible after stepping back. |
| `POM2-50-words.txt`, `POM2-150-words.txt` | English copy for directories and the technical press. |

### DIX for YouTube — 90 seconds

Show what POM2 emulates. Use the left column to point out something the
viewer can see or hear, then explain the Apple II behaviour behind it.
Keep the chapter name above the copy and the captured picture unobstructed.
Keep the French Touch credit, visible URL and QR code throughout. Include
`https://github.com/Fr3nchT0uch/DIX/` in the YouTube description when posting.

| Start | Chapter | DIX menu choice | Seconds from boot | Duration |
|---|---|---:|---:|---:|
| 0:00 | French Touch opening | Before selection | 9.7 | 8 s |
| 0:08 | Crazy Cycles II — Part I | 7 | 41.5 | 16 s |
| 0:24 | Plasmagoria | 5 | 53 | 10 s |
| 0:34 | Raster Bars | 6 | 63 | 9 s |
| 0:43 | Mad Effect | 9 | 53 | 10 s |
| 0:53 | Unreeeal Superhero 3 Tribute | 11 | 53 | 9 s |
| 1:02 | Oldskool Fort et Vert | 14 | 48 | 10 s |
| 1:12 | Crazy Cycles II — Part III | 7 | 181 | 18 s |

1. Boot `disks_3.5/DIX-fix.po` in the POM2 SDK on an enhanced Apple //e PAL
   with Mockingboard in slot 2, SmartPort in 5 and Le Chat Mauve Féline in 7.
   Boot separately for each menu choice. At 25 s start pressing Right at
   0.3 s intervals, once per menu position, then Return on the next beat.
2. Record the picture and sound on the same emulated clock. After each
   2,048-cycle slice, pull the stereo mix with `Core::pullAudio` up to
   `round(totalCycles * 48000 / 1015625)` samples per channel. Capture
   `renderFrame()` whenever `lastVideoFrameStart()` changes.
3. Use the nearest PAL frame to each start time above (19.968 ms per
   frame). Match the audio start to that frame. Adjust each excerpt towards
   −16 LUFS with 2 dB of peak headroom and short fades at the cuts.
   Export 1080p50 H.264 with stereo AAC at 48 kHz, 256 kb/s and chapter
   markers. Verify the QR code and compare each excerpt with its recorded
   mix. The temporary capture and editing scripts were
   removed on 2026-12-12.

#### On-screen copy

The eight chapters have eleven text changes. The longer Crazy Cycles II
excerpts give the viewer time to follow an effect before reading how it
works. The last five seconds invite the viewer to try the same demo.

| Start | Heading | Text |
|---|---|---|
| 0:00 | An Apple II in action | POM2 emulates the Apple //e drawing this portrait and the Mockingboard playing the music. |
| 0:08 | Two logos, one line | Watch the logos trade places. POM2 can switch video modes halfway across a line. |
| 0:16 | Timing each switch | POM2 times each switch to the CPU clock. One cycle can shift an edge. |
| 0:24 | 16 colours in motion | Follow the ripples. In low resolution, POM2 reads two colours per byte, one above the other. |
| 0:34 | PAL at 50 Hz | Watch the bars cross. POM2 emulates all 312 lines of the PAL frame, including the ones off screen. |
| 0:43 | Drawing a silhouette | See the face emerge? POM2 follows the switch between low and high resolution across each line. |
| 0:53 | Six voices in stereo | POM2 emulates two Mockingboard sound chips. Listen for three voices on each side. |
| 1:02 | Two modes, one screen | Watch the bars slide over the lettering. POM2 switches between fine detail and blocks of colour as DIX runs. |
| 1:12 | Two pages of video | Watch the ribbons. POM2 reads two pages of video memory to draw a single frame. |
| 1:19 | Inside a scanline | POM2 follows page switches within a line as the letters scroll past. |
| 1:25 | Try POM2 online | Choose Crazy Cycles II in the browser demo. No installation needed. |

#### YouTube description

> I’m the author of POM2, a free Apple II emulator. Watch the two logos
> trade places at 0:08. The Apple //e can change video modes before it
> finishes drawing a single line. POM2 follows those changes as the CPU runs.
>
> At 0:53, listen for the two sound chips of the Mockingboard, one on
> each side of the stereo mix. All the music comes from DIX, recorded
> alongside the picture in POM2.
>
> Try POM2 in your browser and choose Crazy Cycles II in the DIX menu.
> https://habib256.github.io/pom2/wasm/
>
> Demo and music from DIX by French Touch
> https://github.com/Fr3nchT0uch/DIX/

### How we made the first cuts

1. **Capture the Apple II screen.** Use [pom2_corpus](../tests/corpus/README.md)
   with `--video` to save one PNG per emulated frame. For DIX, reuse
   `build/corpus_video/dix-menu/` or regenerate it with
   `build/pom2_corpus --title dix-menu --video build/corpus_video`.
   The [script](../tests/corpus/corpus.manifest) boots an Apple //e PAL,
   presses Left at 25 s and Return one second later. The four cuts start
   at PNG indices 476, 930, 1940 and 2290.
2. **Boot the protected disk.** Choplifter kept returning to its title
   screen during these takes. We switched to the local Bandits WOZ,
   checked its SHA-256 against [bandits-flux](../tests/corpus/protected.manifest)
   and confirmed 19 FLUX tracks in the loader log. Use a temporary manifest
   with the local disk path, preset `iie-u`, drive 1, `run 30`, `key SPACE`,
   `run 20`, then `check game`. The intermediate title check disagreed
   with the last exported frame, so we omitted it for filming. Investigate
   that mismatch separately before using this run as test evidence.
3. **Record the desktop panels.** We linked a temporary copy of POM2
   against the existing build, used an isolated `POM2_CONFIG_DIR` and
   captured only its OpenGL framebuffer with `glReadPixels` before buffer
   swap. One take opened Disk Inspector at boot. Another enabled rewind
   recording, sent Space at 32 s, opened Beam Inspector and Debugger at
   38 s, paused at 45 s and called `debugStepBack()` nine times. All nine
   calls succeeded. These times are wall-clock seconds in the desktop app.
4. **Edit and verify.** Python and Pillow composed the frames, English
   captions, credits and browser URL. Only the two Bandits edits still use
   the Python-generated scores. The DIX revision above replaces the menu cut.
   FFmpeg encoded 1920 × 1080 H.264, CRF 15, yuv420p and AAC at 192 kb/s.
   We inspected sample frames, checked both streams with ffprobe, decoded
   each 20-second file end to end and compared the Desktop copies byte
   for byte. The working scripts (`make.py`, `make2.py`, `render.py`,
   `debug.py`, `music.py`) were temporary files in `/tmp/p2film/`.
   The extracted frame sequences were removed to recover space.

### Priorities for the next cut

1. Capture the game and Disk Inspector together on one clock so viewers
   can connect a particular read to the screen change. Label speed changes.
2. Compare the Crazy Cycles II scroll and music with a real PAL Apple II.
3. Enlarge the pixel address and the changing program counter. Hold one
   before-and-after Step Back example long enough to read on a phone.
4. Save a reusable capture script and edit timings in the repository.
   Keep third-party disk images and raw footage outside the repository.

## Log

One line per post, so the same news never goes twice to one place.

| Date | Place | Link | Version |
|---|---|---|---|
| 2026-10-28 | Applefritter | [POM2 1.0 thread](https://www.applefritter.com/content/pom2-10-apple-ii-emulator-c-plus-ntsc-pal) | 1.0 |

# Making POM2 known

Where to present POM2, what to say there, and how to stay welcome. Links were
checked on 2026-12-12 unless marked otherwise.

## The rules

1. **One thread per place.** Reply in the first thread for every release; never
   open a second one. Post for a minor version (1.4, 1.5), not for a fix.
2. **Show before describing.** Every post carries the
   [browser version](https://habib256.github.io/pom2/wasm/) or a clip of 20
   seconds at most. No installation is the best argument.
3. **One use per post.** A player, a demo fan and a 6502 developer do not want
   the same paragraph. Pick one of the texts below.
4. **Read the rules of the place first**, and follow its customs on
   self-promotion. Say in the first line that you are the author.
5. **Stay for the answers.** A post left without replies does more harm than no
   post. Bugs go to [GitHub issues](https://github.com/habib256/pom2/issues).
6. **Claim only what a reader can check** (table below). Speak of what POM2
   does; do not run down another emulator.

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

## Where

### 1. Reference pages: do these first

They need no upkeep beyond a version number, and people find them by searching.

| Place | What to do | State |
|---|---|---|
| [Emulation General Wiki, Apple II](https://emulation.gametechwiki.com/index.php/Apple_II) | Add POM2 to the PC table: platforms, version, licence, and the models (II, II+, //e, //e Enhanced, //c, //c Plus: yes; IIGS: no) | Not listed |
| RetroArch core downloader and [docs](https://docs.libretro.com/) | Wait for the core info: [PR #2223](https://github.com/libretro/libretro-super/pull/2223). The recipe and the documentation page come after ([RELEASE-016](backlog/release.md)) | Open |

Until the core is in the downloader, send RetroArch users to the
[libretro release](https://github.com/habib256/pom2/releases/tag/libretro-v1.3.2)
and do not say it is available on Batocera, Recalbox, RetroPie or EmuDeck.

### 2. Communities

| Place | Angle |
|---|---|
| [Applefritter](https://www.applefritter.com/), Apple II section | Update the existing thread: a protected WOZ or a PAL demo on video |
| [r/apple2](https://www.reddit.com/r/apple2/) (not checked: the site refuses automated visits) | "Play it in your browser", demo link first |
| [comp.sys.apple2](https://groups.google.com/g/comp.sys.apple2) | Plain text for 6502 developers: debugger, Beam Inspector, headless runner |
| Discord [Retro Gaming Network](https://discord.gg/A98SXF4tzG), [Apple 77](https://discord.gg/pXVANAj) | No announcement: help when a disk or a video timing question comes up, and mention POM2 when it answers it |

### 3. Press

| Place | What to propose |
|---|---|
| [Juiced.GS](https://juiced.gs/) | A technical article, for instance "Watching the beam and the flux: debugging an Apple II from the inside" |
| [Call-A.P.P.L.E.](https://www.callapple.org/) | A news item or an article on disk preservation and WOZ |
| [Indie Retro News](https://www.indieretronews.com/) | A short release note, two screenshots, the browser link. For a minor version only |

One article at a time for each magazine: wait for an answer before proposing
another, and do not send the same text to two of them.

### 4. People whose work POM2 runs

Demo authors, crackers and preservationists: write only with something useful
to them, such as a reproducible result on one of their titles. Ask before
publishing a video of their work, and credit them in it.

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

**Developers** (comp.sys.apple2, Applefritter)

> **POM2 1.3.2, an Apple II emulator with a debugger for 6502 work**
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

**Thread update** (any existing thread)

> POM2 x.y is out. The change you are most likely to notice: [one sentence].
> Try it in the browser: https://habib256.github.io/pom2/wasm/
> Notes: https://github.com/habib256/pom2/releases/latest

## Material to prepare

- [ ] A 20-second clip of DIX in PAL (with its authors' agreement)
- [ ] A 20-second clip of a protected WOZ starting, the Disk Inspector open
- [ ] Two screenshots: a game with the monitor frame, the debugger at work
- [ ] The browser demo tried on the day of the post

## Log

One line per post, so the same news never goes twice to one place.

| Date | Place | Link | Version |
|---|---|---|---|

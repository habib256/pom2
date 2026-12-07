# Community needs, 2023-2026 software and media formats: what Apple II users and authors ask of emulators (research 2026-11-18)

Scope note: findings are dated and mapped against POM2 status as recorded in
`CLAUDE.md`, `docs/test_corpus.md`, `docs/backlog/{storage,validation,parked,possibilities}.md`
and `docs/decisions/project-scope.md` (read 2026-11-18; no source code read).
Mapping legend: **IN** = already in POM2 per its docs · **BACKLOG** = listed
in a backlog/possibilities file · **ABSENT** = no mention found in POM2 docs ·
**VERIFY** = POM2 docs are silent or ambiguous, worth a check.
Search engines returned nothing usable for r/apple2 threads, AppleFritter
2024-2026 complaint threads, the Apple2Infinitum Slack, Juiced.GS or the MAME
bug tracker; the pain-point picture therefore rests mainly on **GitHub issue
trackers** (AppleWin, Apple2TS), which were queried directly through the
GitHub API on 2026-11-18.

## 1. Recurring community pain points and feature requests (2023-2026)

### Takeaway
Users on the trackers still ask for things POM2 already ships: periodic
disk write-back, real full screen, non-US keyboards, //c / //c+ / 3.5",
accelerators, blank-disk creation, fast disk. The open needs are narrower:
specific protected WOZs that fail (Phantasie, Prisoner 2), cycle-exact
mid-line raster demos (Hectic), RamWorks bank-select edge cases, raw-binary
"insert and run", bundled boot disks, an MCP/agent interface, real-drive
access over USB (Applesauce), and in-app manuals.

### Cited Findings
- **AppleWin's most-commented 2024-2026 issues** (GitHub search sorted by comments, run 2026-11-18): #1401 "AppleWin Roadmap" (75 comments, opened 2025-05-22), #1374 "Full Screen Isn't Full Screen" (31, open since 2025-02-05), #1363 right-click drive buttons to manage new disk images (27, closed), #1321 "Apple ][+ claims to have 80 column card" (25), #1278 "WOZ: Phantasie fails to boot" (23, **open since 2024-02-16**), #1341 "Unable to configure an Apple //e with 64K only" (22), #1495 "Saturn128 in AppleWin" (22, 2026-04-27), #1444 "Write disk image to disk periodically" (14), #1482 "Loading raw binary files directly into RAM" (15), #1268 "Symbols at right of P not working with non-US keyboard layout" (10, **open since 2024-01-02**) — [GitHub search API, AppleWin/AppleWin](https://github.com/AppleWin/AppleWin/issues)
- AppleWin roadmap (2025-05-22) long-term items: official Linux/macOS/Pi ports, **3.5" floppy (for //c+)**, **//c and //c+ support**, Laser 128 family; IIgs explicitly out of scope; considering an ImGui/SDL2 cross-platform UI — [AppleWin #1401](https://github.com/AppleWin/AppleWin/issues/1401). → POM2: //c, //c+, 3.5", ImGui UI, macOS/Linux/WASM are **IN**; Laser 128 is **out of scope** (`project-scope.md`, "Clones").
- **Lost saves**: "Two days into an Ultima I playthrough, my computer crashed… AppleWin never actually wrote any changes back"; asks for "5 seconds without an emulated write triggers a background write" (2025-10-21) — [AppleWin #1444](https://github.com/AppleWin/AppleWin/issues/1444). → POM2 **IN** (floppy autosave ~1 s after drive goes quiet; HDV/CFFA/SmartPort autosave; CLAUDE.md 2026-09-10/09-19).
- **Non-US keyboard**: on a Spanish Windows layout "the three keys at left of the P key are not emulated. I can't get the [ ] { } \ | symbols typed" (open since 2024-01-02) — [AppleWin #1268](https://github.com/AppleWin/AppleWin/issues/1268). Deater (Peas­ant's Quest page, 2025-2026): "it's always a pain trying to backspace in an emulator because a modern keyboard doesn't match up well with the actual Apple II one" — [deater.net peasant](http://www.deater.net/weave/vmwprod/peasant/). → POM2 **IN** (`KeyChord.h` layout-aware Ctrl chords, AZERTY, AltGr, `keyboard_alt_apple_keys`; Backspace = left arrow per USER-GUIDE).
- MAME PR #12756 added UK and French Apple IIe/IIc variants and fixed the 80/40 and language switches; the French keyboard ROM carries two AZERTY copies and no US map; real machines switch layouts with a physical switch — [MAME PR #12756](https://github.com/mamedev/mame/pull/12756) (date not shown in the search snippet). → POM2: **VERIFY** whether a localized //e keyboard ROM / layout switch exists (POM2 has the AN2-banked French Touch char ROM; no localized-keyboard profile is mentioned in the docs read).
- **Full screen**: "when you go full screen, Applewin runs in a tiny window… I would like the program to go from top of screen to bottom" (2025-02-05, 31 comments, open) — [AppleWin #1374](https://github.com/AppleWin/AppleWin/issues/1374). → POM2 **IN** (kiosk/full-screen toggle); "menus come back at the screen edge" is **BACKLOG** (possibilities.md).
- **Raw binaries**: users with "a great many… programs that were contained within a single binary file" used to insert a raw binary and boot it; broke in AppleWin 1.30.15 (issue 2026-03-29, closed) — [AppleWin #1482](https://github.com/AppleWin/AppleWin/issues/1482). → POM2 partial **IN**: `--load addr:file` + `--run`, `pom2_disk boot` builds a disk that starts a binary with no OS; a GUI "drop a .bin / BRUN-file and run it" path is **VERIFY**.
- **Bundled boot disks**: proposal to ship a ProDOS disk alongside DOS 3.3 "on the grounds that most users are using ProDOS" (2025-01) — [AppleWin #1365](https://github.com/AppleWin/AppleWin/issues/1365). → POM2 **BACKLOG** (possibilities.md: "Offer to download the DOS 3.3 System Master and ProDOS", blocked on licensing). Note: POM2 already ships its own GPL disk builder (`pom2_disk new`), so a blank ProDOS/DOS data disk is covered; the OS itself is not.
- **RamWorks edge cases** (from the Apple2Infinitum Slack #emulators, 2026-10-25): RamWorks has four bank ports `$C071/$C073/$C075/$C077`, AE encouraged `$C073` only; Titan-compatible software uses `$C071`; Checkmate MultiRAM accepted any `$C070-$C07F`; "The display always reads from auxiliary bank 0… except $400-$7FF will read from bank 0 always, and writes are discarded unless bank 0 is selected" — [AppleWin #1534](https://github.com/AppleWin/AppleWin/issues/1534). → POM2 **IN** for the four ports (`CLAUDE.md` memory map `$C071/3/5/7`); the **`$400-$7FF` reads-bank-0 rule is VERIFY** (not stated in docs read). Relevant because A2osX 1.00 now mandates its 16 MB RamWorks-aware ProDOS.FX (§2).
- **Accelerators**: "Given the large number of new upcoming cards that will have embedded accelerators, it may be time to model accelerator cards… a major difference between making AppleWin globally faster vs having an accelerated CPU" (2026-10-21) — [AppleWin #1531](https://github.com/AppleWin/AppleWin/issues/1531). → POM2 **IN** (TransWarp, Zip Chip, FASTChip, //c+ CGGA; bus clock decoupled from accelerated CPU).
- **Mid-instruction soft-switch timing**: TXTCLR/TXTSET via `LDA ($02,X)` lands at the wrong cycle in AppleWin vs a real //e (2025-02-21, open, 2 reactions) — [AppleWin #1386](https://github.com/AppleWin/AppleWin/issues/1386), test from [sosaria7/appleinpc #9](https://github.com/sosaria7/appleinpc/issues/9). → POM2 **VERIFY**: test_corpus.md says `$C0xx` reads sample at the *last* cycle of the instruction and lists "non-last-cycle `$C0xx` accesses, e.g. RMW" as still open; the sosaria7 test is a cheap, hardware-backed (screenshot from a real //e) regression to add.
- **Apple2TS open issues 2024-2026** (GitHub API, 2026-11-18): #218 "Add MCP server interface" (2026-05-03) and #226 "AI agent enhancements (local LLMs, multimodal screen captures)" (2026-05-21) are its two most-reacted open issues; #180 "attaching a real floppy disk drive via USB" using the Applesauce API (2025-07-25); #59 "Saving time travel snapshots too slow with 32 MB disk images like Total Replay" (2024-02-26); #77 view game manuals in a side pane (2024-07-28); #193 Alpha Syntauri support (2025-12-01); #271 `.d13` support (2026-07-27); #536 "Option for speedy disk drive access" (2026-11-10) — [ct6502/apple2ts issues](https://github.com/ct6502/apple2ts/issues). → POM2: AI control server **IN** (HTTP; an MCP front-end is **ABSENT** and cheap); `.d13` **IN**; disk turbo **IN**; rewind deliberately excludes block media (**IN**, by design); real-drive USB (Applesauce API) **ABSENT**; manuals pane **ABSENT**; Alpha Syntauri **ABSENT** (falls under the frozen a2bus tail).
- **Apple2TS mb-audit findings** (2026-08-25): T1 reads one count low after a high-byte store "related to… advancing devices at instruction boundaries"; inactive timers raising IFR; continuous→one-shot rearm — [apple2ts #364](https://github.com/ct6502/apple2ts/issues/364), umbrella [#365](https://github.com/ct6502/apple2ts/issues/365) "precise sub-instruction timing for hardware I/O and raster events". → POM2 **IN** (mb-audit is already cited in DEV.md and the 6522/AY parity audits; Mockingboard is core with goldens).
- Copy-protection failures that stay open: Phantasie WOZ "does not boot in AppleWin. It does boot in MAME (251, 262)" (2024-02-16, open) — [AppleWin #1278](https://github.com/AppleWin/AppleWin/issues/1278); Prisoner 2 "weak-bits check with a very narrow range"; changing the WOZ optimal bit timing to 33 made it boot (2021) — [AppleWin #1005](https://github.com/AppleWin/AppleWin/issues/1005); Wizardry's protection seemed to need the write-protect state, which MAME's read-only mode did not simulate (2019) — [Data Driven Gamer](https://datadrivengamer.blogspot.com/2019/08/game-85-wizardry-proving-grounds-of-mad.html). → POM2: weak-bit/no-flux noise model and WOZ timing **IN**; Phantasie and Prisoner 2 are **ABSENT** from the corpus — attached images are on the AppleWin tracker, making them low-cost additions to VALIDATION-003 / the optional protected corpus.

### Inferences
- POM2 already answers most "UX" complaints found on trackers (autosave, full screen, layouts, blank disks, //c+). Its remaining gaps vs the community wish-list are mostly *peripheral conveniences* (MCP wrapper, manuals pane, raw-binary drop, bundled OS disks) and *specific failing titles*.
- The AI/MCP requests on Apple2TS (2026) suggest POM2's existing AI control server is a differentiator worth surfacing; an MCP adapter over the existing HTTP endpoints is likely small.

### Gaps
- No reddit / AppleFritter / comp.sys.apple2 / Slack-summary threads from 2023-2026 surfaced via search; complaints about mouse capture, joystick calibration and sound latency could not be sourced for this period (the searches returned non-Apple-II results). AppleWin #551 "Mouse speed option" (2018) and #200 "Configuration for joystick emulation?" (2014) are old open items, so not dated to the window.
- MAME's own bug tracker (mametesters) was not reached.
- GitHub reaction counts are tiny (max 3), so "most requested" is weakly supported; comment counts were used as a proxy.

## 2. Notable 2023-2026 Apple II software and what it needs

### Takeaway
New demos cluster around Deater/Desire (Mockingboard + 128K //e, VBLANK-sync
raster tricks, qkumba fast loaders), French Touch (DIX 2024, Digidream 2) and a
few newcomers; the strongest test candidates are **Hectic (Outline 2026)**,
**Midline (Outline 2023)**, **Monster Splash (Demosplash 2025)**, **Driven
(Demosplash 2024)**, **Second Reality (2023)** and **Lemm** on //c. New
mass-storage software (Total Replay 6.x, Total Reprint, A2osX 1.00, Peasant's
Quest HDV) wants 32 MB ProDOS volumes, Mockingboard speech, SHR artwork, //c
joystick/mouse detection and RamWorks.

### Cited Findings
**Demoscene (pouet Apple II list, page 1, fetched 2026-11-18 — [pouet prodlist](https://www.pouet.net/prodlist.php?platform%5B%5D=Apple+II&order=release))**
- 2024: DIX (French Touch demopack, 5th Demosplash 2024, Nov 2024); Driven (Desire, 1st Demosplash 2024); Digidream 2 - SID Voice Edition (French Touch, May 2024); A Floppy Disk of Riven (VMW, May 2024); Dancing Blobs / Cosmic Fish (Desire 256b, Outline 2024); hhhh, dsr wires (Lovebyte 2024); Apple II Xmas 2024 (Guinea Pig Gang).
- 2025: Heartbeat / Tri-scroll / Blackhole / Mad Compute (Lovebyte 2025); a2 starpath (2nd Outline 2025); Apple II Scroll Block (Desire::Otomata Labs, 2nd Outline 2025); **Applestigation (Lethargy, 1st at t0ad 2025, Sep 2025)**; Monster Splash (Desire, 1st Demosplash 2025).
- 2026: Rain in Peasantry, star lady (VMW); **Hectic (Desire 256b, 3rd Outline 2026, May 2026)**; **lost (Number Nine, 4k, May 2026)**; X-Mas Demo 2026 and Apple II AI (8-Bit-Shack, Flashback Symposium 2026, Nov 2026).
- Deater's full list (Outline 2023 "Midline", Xmas 2023, Second Reality Demosplash 2023, Driven 2024, Xmas 2024, Rewind2, Easter 2025, Scroll Block, Monster Splash, Star Lady, TMBG2 2025, Rain 2026, Tiratok 2026, Hectic Outline 2026) — [deater.net demos](http://www.deater.net/weave/vmwprod/demos/) (served on plain HTTP; the HTTPS certificate is mismatched).

**What they require (author pages)**
- **Hectic** (Outline 2026): "requires an Apple IIe specifically because it uses the VBLANK register to sync the beam position"; "even with code that *should* give consistent beam placement it isn't lining up on the MAME emulator. (Update: apparently it is known that older versions of MAME VBL is off by 25 cycles and this should be fixed in the 0.288 release) Applewin and real hardware are giving more or less the same results" — [deater outline_2026](http://www.deater.net/weave/vmwprod/outline_2026/). Apple2TS fails it ("keeps flashing between lores and hires") — [apple2ts #295](https://github.com/ct6502/apple2ts/issues/295) (2026-08-02). → POM2: the `$C019`/VBLINT one-cycle fix (CHANGELOG 2026-11-08) and the PAGE2/HiRes hpos-25 placement are **IN**; Hectic itself is **ABSENT** from the corpus — a near-perfect regression title (256 B, //e, VBLANK sync, hi-res/lo-res/text mixed, known-bad in two emulators).
- **Midline** (Outline 2023): VBLANK on //e "you actually can only get the start within a 7-cycle range… repeat the detection 7 times, backing off by a cycle each time"; "The IIc model does something completely different" — [deater outline_2023](http://www.deater.net/weave/vmwprod/outline_2023/). → **ABSENT** from corpus; same value as Hectic.
- **Monster Splash** (Demosplash 2025): Apple IIe 128K + Mockingboard; "will not work on a IIc or IIgs"; //c VBLANK "you have to go through the mouse firmware in slot 4 and that's trouble since I am playing Mockingboard music also on slot 4"; AppleWin and MAME tested; "modern Mockingboard replicas use AY-3-8913 variants of the chip, which sound worse than AY-3-8910… (we've verified the chips are actually different at the silicon level)"; "the Mockingboard has high pass filters on the output which messes with some chiptune effects (especially envelope-driven bass)" — [deater monstersplash](http://www.deater.net/weave/vmwprod/monstersplash/). The Driven page says "low pass filters" for the same remark — [deater driven](http://www.deater.net/weave/vmwprod/driven/) (the two pages contradict each other on low- vs high-pass).
- **Second Reality** (1st Demosplash 2023): //e/IIc/IIgs + Mockingboard + 128K, two disks, qboot raw-sector booters with no DOS; aux RAM used as ramdisk because "Having interrupts enabled would make disk accesses fail"; names French Touch's Fast Loader and Imphobia's Low Tech as the only loaders that read disk while playing music; later "should now work on IIc and IIgs… Tested on MAME" — [deater second](http://www.deater.net/weave/vmwprod/second/). → POM2 has `fastloader.woz` in its test-media archive (CLAUDE.md) — **IN** for the French Touch loader; Second Reality is **ABSENT** (good multi-disk swap + aux-ramdisk test).
- **Lemm**: "the extremely touchy VBLANK split/screen effect" fixed for IIc "at least under MAME"; "assuming your emulator supports the VBLANK register" — [deater lemm](http://www.deater.net/weave/vmwprod/lemm/). → //c VBLINT path **IN** (Digidream //c fix 2026-11-07); Lemm is **ABSENT** from corpus.
- **Rewind2**: "might work on a IIc with Mockingboard, but the graphics won't be smooth because I don't have IIc VBLANK code that works when the Mockingboard is generating interrupts" — [deater rewind2](http://www.deater.net/weave/vmwprod/rewind2/).
- **Heartbeat** (Lovebyte 2025): "Mockingboard in Slot #4… music only comes out the left channel"; uses the AY as a 4-bit DAC at ~8 kHz by writing volume registers every ~128 cycles — [deater lovebyte_2025](http://www.deater.net/weave/vmwprod/lovebyte_2025/). → POM2 **VERIFY**: the fresh-install map puts the Mockingboard in **slot 2** (DIX scans); slot-4-hardcoded titles (Heartbeat, Scroll Block "Mockingboard… timer interrupts", much of deater's catalogue, Lemm's mouse-vs-MB note) need slot 4 — POM2 slot 4 = mouse by default (Extasie). A per-title preset or a visible "this title wants MB in slot 4" hint in the corpus manifest would help.
- **Peasant's Quest** v0.3 (8 Sept 2026): "I suggest you use the prodos image and not the floppies"; Trogdor speech needs "a Mockingboard with one of the optional SSI-263 chips"; hard-drive image "useful on emulators and gets rid of the need of disk swaps" — [deater peasant](http://www.deater.net/weave/vmwprod/peasant/). → SSI263 + HDV **IN**.
- French Touch: Digidream 2 (May 2024) came with the article "Something is very wrong with the AY-3-8913": the 8913 "sounded saturated and muffled", bass-envelope output "very distorted" vs a YM2149; FT published an AY-3-8913→8910 adapter — [fenarinarsa ?p=3183](https://fenarinarsa.com/?p=3183), [Hackaday 2025-04-15](https://hackaday.com/2025/04/15/something-is-very-wrong-with-the-ay-3-8913-sound-generator), [Fr3nchT0uch adapter](https://github.com/Fr3nchT0uch/AY-3-8913_to_AY-3-8910_Adapter). → POM2 models the 8913 register **read-back** (parite-ay8910 audit) but no analog **output character** (saturation / Mockingboard output filter) is mentioned in the docs read: **ABSENT** — candidate "AY chip / Mockingboard revision voicing" option (Supported tier, not core).
- Fenarinarsa, "The Apple II and the demoscene, a late bloomer" (2025-03-23, from a Revision 2024 seminar): "Emulators are 99.99% accurate!" but "Advanced demos often use the 0.01% not correctly emulated"; "Currently, only Accurapple does reproduce exactly what you can see on a real Apple II"; on mode changes "99% of emulators don't show the real thing" with "video artifacts during 2 cycles (14 pixels)"; targets are "mostly PAL" — [fenarinarsa ?p=3452](https://www.fenarinarsa.com/?p=3452). → POM2 already cites Accurapple's logic-analyser traces (DEV.md, v1.2.1 notes); the "exact transition cycle within a character clock" is an explicit **scope-out / later refinement** in DEV.md and test_corpus.md — this quote is the community statement of why it matters.

**Games / collections / OS**
- **Total Replay** (4am): v5.0.1 (2023-11-13), v5.1 (2024-02-16, Mockingboard fixes), v5.2 (2024-09-09; fixes "H.E.R.O which assumed that a card in slot 4 of a //c must be a mouse"), **v6.0 (2026-06-04)**: shows games' **super hi-res artwork on launch "on Apple IIgs or other supported hardware"**, Mockingboard speech reset + mono/stereo detection + removed A2FPGA false positive, compatibility with ROMx/BOOTi and "devices lacking the SmartPort API", mouse detection, //c+ acceleration fix; **v6.1 (2026-08-11)**: "Add support for Appletini card for displaying super hi-res artwork", "Fix joystick detection on Apple //c" — [4cade releases](https://github.com/a2-4am/4cade/releases). v6.0 = 519 games on one 32 MB ProDOS image — [4am Mastodon](https://mastodon.social/@a2_4am/116692026599759651). Requirements: 64K, Applesoft in ROM, a device mounting a 32 MB ProDOS volume — [archive.org TotalReplay](https://archive.org/details/TotalReplay). → POM2: `hdv/Total Replay v6.1.hdv` is already named in release-1.0.md (**IN** as local media); SHR artwork via VidHD is **BACKLOG** (DISPLAY-001 partial); Appletini **ABSENT** (could not identify the card — see Gaps).
- **Total Reprint** v1.0 (2025-07-24): hard-drive-installable Print Shop by 4am — [A2Central](https://a2central.com/2025/07/total-reprint/). → strong end-to-end test for POM2's ImageWriter / Grappler+ path (**ABSENT** from corpus).
- **A2osX 1.00** ("Updated August 20, 2026"): 65C02 + 128K //e enhanced or newer; "Added support for RamWorks memory expansion, up to 16 Mb RAM… ProDOS.FX/16M is now mandatory"; optional block device, network card, SSC, clock — [A2osX GitHub](https://github.com/A2osX/A2osX). → POM2: Uthernet I/II, SSC, ThunderClock, RamWorks **IN** (A2osX's CS8900A driver already read in the 2026-11-01 audit); RamWorks size ceiling vs "16 Mb" **VERIFY**.
- **ProDOS 2.4.3** is current; "Thunderclock driver updated to work beyond 2023, up to 2028"; also fixes a crash when starting A2osX; **2.5 alpha 8** is the current pre-release (no dates on page) — [prodos8.com](https://prodos8.com/), [ProDOS 2.4.3](https://prodos8.com/releases/prodos-243/). → ThunderClock **IN**; worth a pinned check that the ThunderClock year path behaves for 2026-2028 under 2.4.3 (**VERIFY**).
- New hardware the software targets: A2FPGA (HDMI, emulates Mockingboard and **SuperSprite in slot 7**) — [ReActiveMicro wiki A2FPGA](https://wiki.reactivemicro.com/A2FPGA); A2DVI (Pico, HDMI, no IIgs) — [AppleFritter A2DVI](https://www.applefritter.com/content/a2dvi-apple-ii-digital-video); ∀2 Analog (RP2040 VGA + Wi-Fi; initial Super HiRes in firmware) — [Hackster](https://www.hackster.io/news/2-retro-computing-s-rp2040-powered-analog-adds-a-vga-output-wi-fi-connectivity-to-your-apple-ii-cb76872dc533). → SuperSprite (TMS9918 + sprite overlay) is **ABSENT** in POM2 docs, though the TMS9918 core exists (E-Z Color) — the cheapest possible new card if a named title needs it.

### Inferences
- The most valuable corpus additions are small, free, author-published disks with known-bad results in other emulators: Hectic, Midline, Monster Splash/Driven (Mockingboard + aux + qboot), Second Reality (two-disk), Lemm on //c, Heartbeat (AY-as-DAC on slot 4). All are downloadable from deater.net with GPL-ish source on GitHub (dos33fsprogs).
- Several deater titles hard-code the Mockingboard in slot 4 while POM2's default map puts it in slot 2: a corpus or UI hint per title avoids false "doesn't work" reports.
- SHR on non-IIgs hardware (VidHD, Appletini, ∀2 Analog, A2FPGA) is becoming a real software target (Total Replay 6.x), which raises DISPLAY-001's priority above "partial".

### Gaps
- Could not verify: Nox Archaist updates 2023-2026 beyond POM2's own notes; "Lancaster"; KansasFest HackFest 2023-2026 entries; CP/M-65, Applecorn, A2Stream, Contiki/IP65, Marinetti release activity (searches returned nothing on them).
- Could not identify **Appletini** (4am names it in v6.1 notes; searches return nothing).
- Applestigation (Lethargy) and "lost" (Number Nine) hardware needs: pouet pages not read; no other source found.
- Revision 2025/2026 and Silly Venture / Forever Apple II entries: none surfaced; French Touch has no confirmed party release after DIX (Nov 2024).
- The MAME "VBL off by 25 cycles, fixed in 0.288" claim is deater's second-hand statement; MAME 0.288 whatsnew was not read.

## 3. Disk / flux / media format evolution and preservation

### Takeaway
No WOZ, A2R or MOOF specification change was found for 2023-2026: WOZ 2.1
(FLUX chunk, 2021-06-16) and A2R 3.x (2021-09) remain current; the news is
institutional (Library of Congress format descriptions, 2025). POM2 already
reads and writes WOZ 2.1 FLUX and MOOF; its format gaps are A2R (raw capture),
DiskCopy 4.2, ShrinkIt archives, and use of the WOZ INFO/META metadata.

### Cited Findings
- WOZ 2.1 (June 16, 2021): FLUX chunk with 125 ns ticks, INFO version 2→3, `FLUX Block` and `Largest Flux Track`; FLUX entries override TMAP; INFO v2+ carries **Boot Sector Format**, **Optimal Bit Timing**, **Compatible Hardware** bitfield (][, ][+, //e, //c, //e Enh, IIgs, //c+, ///, ///+), **Required RAM**; optional WRIT chunk; META keys include `requires_ram`, `requires_machine`, `side`, `side_name` — [WOZ 2.1 reference](https://applesaucefdc.com/woz/reference2/). The page lists no emulator test-image set.
- A2R 3.x: created September 2021, not backward-compatible with 2.x; header `A2R3`; raw flux moved from `STRM` to `RWCP` chunk — [A2R 3.x reference](https://applesaucefdc.com/a2r/); Library of Congress describes A2R 3.x as "in use as of 2025" — [LoC fdd000643](https://www.loc.gov/preservation/digital/formats//fdd/fdd000643.shtml); LoC also added WOZ — [LoC fdd000642](https://www.loc.gov/preservation/digital/formats//fdd/fdd000642.shtml), blog [LoC "The Signal", 2025-06](https://blogs.loc.gov/thesignal/2025/06/new-file-format-research/). A 2024 practitioner explainer: [Tyler Thorsted, 2024-08-16](https://preservation.tylerthorsted.com/2024/08/16/a2r-moof-woz/).
- Prisoner 2: setting the WOZ **optimal bit timing** to 33 made a narrow weak-bit check pass in emulators — [AppleWin #1005](https://github.com/AppleWin/AppleWin/issues/1005) → shows the INFO timing field matters in practice.
- Apple2TS users ask to drive a **real floppy via Applesauce's USB API** — [apple2ts #180](https://github.com/ct6502/apple2ts/issues/180), API at [Applesauce wiki](https://wiki.applesaucefdc.com/doku.php?id=adv:apireference).
- POM2 mapping (from its docs): WOZ 1/2/2.1 incl. FLUX read **and write-back**, MOOF (GCR + MFM, 400K single-sided), 2MG, `.d13`, `.nib`, raw 400/800K/1.44 MB, HDV — **IN** (storage.md STORAGE-011, `disk35_flux_write`, `moof35_load`; Bandits = real FLUX capture with 19 FLUX positions read). **A2R import: ABSENT** (the spec is only cited as a reference in `parite-flopimg-as_dsk-wozfdc-2026-11-01.md`). **DiskCopy 4.2 header/tag decoding: ABSENT** (stated in USER-GUIDE / storage.md). **ShrinkIt `.shk/.sdk/.bxy`, BinSCII: ABSENT** (no mention in docs). Use of WOZ INFO `Compatible Hardware` / `Required RAM` / META `requires_machine` to pick a profile or warn: **VERIFY** (not mentioned). Half-tracked NIB, `.nib` revolution rescale: **BACKLOG (frozen)** STORAGE-007/010.

### Inferences
- An A2R 3.x reader (RWCP → flux → POM2's existing FLUX path) would let POM2 run raw Applesauce captures directly — the preservation community's master format — and close cases where a WOZ conversion lost a protection (the Prisoner 2 pattern). Medium effort, reuses the FLUX engine.
- Honouring WOZ INFO metadata (auto-warn "this disk wants a //e Enhanced / 128K / 13-sector boot") is small and directly addresses mis-configuration reports.
- `.sdk` (ShrinkIt disk archive) remains a common distribution format on Asimov-style archives; transparent unpacking would fit POM2's existing `.zip/.gz` `MediaSource` path.

### Gaps
- No public "WOZ test image set" page on applesaucefdc.com was found (the reference page lists none); the commonly cited test set (and 4am's WOZ-a-day protected list status in 2023-2026) could not be verified.
- Which specific 4am-preserved titles still fail in which emulators in 2023-2026: only Phantasie (AppleWin, open since 2024-02) was found.

## 4. Demoscene-specific breakage and emulator fixes

### Takeaway
The live failure modes in 2023-2026 are VBLANK/beam-position placement
(MAME pre-0.288 off by 25 cycles per deater; Apple2TS not cycle-accurate),
//c VBLINT handling under Mockingboard interrupts, the 2-cycle/14-pixel
mode-switch transition, and Mockingboard analog character (AY-3-8913,
output filtering). POM2 has fixed the first two in its own history; the last
two are explicitly open or absent.

### Cited Findings
- Hectic: MAME misaligned, AppleWin ≈ real hardware — [deater outline_2026](http://www.deater.net/weave/vmwprod/outline_2026/); Apple2TS broken — [apple2ts #295](https://github.com/ct6502/apple2ts/issues/295), umbrella [apple2ts #365](https://github.com/ct6502/apple2ts/issues/365).
- //c VBLANK needs firmware interrupts that conflict with slot-4 Mockingboard use — [deater monstersplash](http://www.deater.net/weave/vmwprod/monstersplash/), [deater rewind2](http://www.deater.net/weave/vmwprod/rewind2/). POM2 fixed the //c VBLINT latch timing for Digidream (test_corpus.md, 2026-11-07).
- Mode-switch artifacts "during 2 cycles (14 pixels)"; "only Accurapple does reproduce exactly" — [fenarinarsa ?p=3452](https://www.fenarinarsa.com/?p=3452). POM2: listed as a later refinement (DEV.md "exact transition cycle within a character clock").
- Mid-instruction soft-switch cycle with `(zp,X)` addressing, real-//e screenshot as oracle — [AppleWin #1386](https://github.com/AppleWin/AppleWin/issues/1386).
- AY-3-8913 sound and Mockingboard output filtering — [fenarinarsa ?p=3183](https://fenarinarsa.com/?p=3183), [deater monstersplash](http://www.deater.net/weave/vmwprod/monstersplash/).
- Fenarinarsa/Grouik's 2020 posts built test screens "afin de coincer les émulateurs qui ne gèreraient pas correctement certains modes" (Chat Mauve modes) — [fenarinarsa Apple II category](https://www.fenarinarsa.com/?cat=12). → POM2's Chat Mauve corpus (§5) is **IN**.

### Inferences
- POM2's DIX-centred corpus covers French Touch well; adding the Desire/VMW 2023-2026 titles would broaden it to NTSC //e VBLANK-sync code written against AppleWin, a different authoring habit from French Touch's PAL/IRL tuning — and those titles are known-bad elsewhere, so a pass is a visible differentiator.

### Gaps
- No pouet comments "doesn't work on AppleWin/MAME" were read (prod pages not fetched); only author pages and trackers.
- No French-scene groups beyond French Touch were found active 2023-2026 (Lethargy and Number Nine nationality unknown).

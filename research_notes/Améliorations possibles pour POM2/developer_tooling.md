# Developer tooling for Apple II / 6502 retro-developers (2023-2026), mapped against POM2

Research date: **2026-11-18**. Scope: what other emulators and tools give 6502 / Apple II developers, what the community asks for, and where POM2 stands. POM2's state comes **only** from its own docs (CLAUDE.md, `docs/debugger-banks.md`, `docs/backlog/ui-debugger.md`, `docs/backlog/architecture-tooling.md`, `docs/backlog/possibilities.md`, plus `grep` over `DEV.md` § AI control server / § `pom2_headless`, `docs/SDK.md`). No POM2 source code was read.

POM2 legend: **IN** = documented as present · **PARTIAL** = present with a documented limit · **BACKLOG/POSSIBILITY** = named in a backlog or possibilities file · **ABSENT** = in none of the docs read (a grep for the keyword in README/DEV/TODO/docs found nothing relevant).

What POM2 already has, from its docs (the baseline for every mapping below):
- Debugger: bank-qualified PC breakpoints (`aux1:$0800`), **one** register predicate per breakpoint (A/X/Y/P/SP/PC against a constant, "without expressions or a configurable bit mask"), single-address R/W/RW watches (**no ranges**), Step / Step Over / Step Out / Run To Cursor, memory viewer with search, edit and undo, a one-line assembler, symbol import (AppleWin, VICE/cc65 `.lbl`, `EQU`/`=` with bank qualifiers), a `.p2map` source-correspondence format of POM2's own, a top-20 profiler, a 256-step history, and interrupt load per frame. `docs/debugger-banks.md` says outright: "Native cc65 `.dbg` import, variable inspection, stack locals and expression evaluation are not implemented", and Z80 / card CPUs fall outside the hooks.
- OS-call trace: ProDOS MLI, SmartPort, Pascal, Monitor, BBC MOS, CP/M BDOS, plus card lines (CLAUDE.md).
- HTTP control server on loopback (`DEV.md` § AI control server): status, cpu get/set, mem get/set (≤4096 bytes, RAM below `$C000`), reset, keyboard, disk/eject, snapshot, session, speed, `screen.ppm`, `screen/text`, mouse, printer port, slot log, printer spool. **There is no breakpoint, step or symbol endpoint.** DEV.md calls it something an "MCP driver" can call, so the MCP layer sits outside POM2.
- `pom2_headless`: `--until ADDR`, `--cycles`, `--registers`, exit codes 3 (flat screen), 4 (budget ran out) and 5 (KIL/STP), `--trace-*`, `--screenshot`, `--screen-text`.
- C++17 SDK facade with `setBusWatch`. `docs/SDK.md` § "What is deliberately not here" says: "No C API and no language bindings".
- Rewind ring (MicroM8-style), PNG screenshots with metadata, cassette ACI/WAV export, a frame-hash corpus runner, host disk tools.
- Possibilities (no ID, not tasks): a **RAM search** panel; **RetroAchievements** recorded as "seen, not for now".

---

## 1. Debugger features in reference emulators that an Apple II emulator could adopt

### Takeaway
The reference retro debuggers (Mesen, Altirra, MAME, VICE, microM8) share a set of tools that POM2 lacks: an **expression language** for conditions and watches, a **file-backed trace logger**, **access counters / memory heatmap**, a **code/data logger**, an **event viewer** that places bus events on the beam, and **reverse debugging** tied to rewind. POM2's bank-qualified addressing is already ahead of most of them on the Apple II's banking problem, which a cc65 developer named as MAME's main weakness.

### Cited Findings
**Mesen / Mesen2 (NES etc., the usual gold standard)**
- Mesen's debugging suite has: a debugger (code, breakpoints, labels, watch values), an **Event Viewer** ("visualize the timing of events such as register reads/writes, NMI, IRQ"), a **Trace Logger** ("view or log CPU and PPU execution traces to a file"), Memory Tools (hex editor + **performance profiler**), an **Assembler** to "edit a game's code or run custom code on the fly", a Lua **Script Window**, a Text Hooker, and label import from **CA65/CC65** or ASM6. That page documents Mesen 0.9.9 and was last updated 2020-02-01 — [mesen.ca/docs/debugging](https://www.mesen.ca/docs/debugging.html)
- Breakpoint conditions use "the same expression syntax as the Watch List". The trace logger shows the last 30,000 instructions, can log to disk, and takes a custom format string — [Mesen docs (search summary)](https://mesen.ca/docs/debugging/debugger.html), [trace logger](https://www.mesen.ca/docs/debugging/tracelogger.html)
- The memory viewer highlights bytes recently read, written or executed (blue, red, green), separates code bytes from data bytes, and has **access counters** for every read, write and exec (sortable, with a Reset to measure one span) and **uninitialised-read** highlighting — [Mesen memory tools](https://www.mesen.ca/docs/debugging/memorytools.html)
- ca65 integration: assemble with `--dbgfile`, then import the `.dbg` file, or let Mesen load it automatically when it sits beside the ROM with the same name. A **CDL (Code/Data Logger)** file can also be loaded — [Mesen: Integration with CC65/ASM6](https://mesen.ca/docs/debugging/debuggerintegration.html)
- **Status, 2026:** the upstream SourMesen/Mesen2 repo was **archived on 2026-06-04** at around version 2.1.1. Development moved to the community fork **MesenCE** (nesdev-org) — [SourMesen/Mesen2](https://github.com/SourMesen/Mesen2), [nesdev-org/MesenCE](https://github.com/nesdev-org/MesenCE)
- **mesen-agent** (a Mesen2 2.1.1 fork) is a headless "emulator and debugger toolkit for AI coding agents". It offers a CLI with frame budgets, input schedules, memory dumps, breakpoints, stepping, call stack, traces, **CDL**, screenshots, AVI and WAV, and save states, plus sandboxed Lua callbacks that "assert invariants" and set the exit code. Output is **JSON Lines with documented exit codes** (0, 2, 3, 4 timeout, 5 Lua failure), and it ships a `SKILL.md` agent skill. Undated, © 2026 — [atonamy/mesen-agent](https://github.com/atonamy/mesen-agent)

**Altirra (Atari 8-bit, the 6502 debugger reference)**
- Current version **4.40, changelog dated 2025-12-31**. It has conditional PC and memory-access breakpoints, **tracepoints**, watchpoints, label decoding and **source-level stepping**, **CC65 symbol loading and DWARF5 debug info from LLVM-MOS `.elf`**, a History pane that folds calls, loops and interrupts automatically, and a **Performance Analyzer** that records a trace you can scrub backwards, with frame thumbnails and CPU timelines, and profiles time ranges. It also has a **verifier** (detects stack wrapping and a stack in page zero) and scripting for custom devices — [virtualdub.org/altirra](https://virtualdub.org/altirra)
- A forum user reports that MADS `.lst` source-level debugging requires the listing to begin with a lowercase "mads " line. This is a user report and may be out of date — [AtariAge thread](https://forums.atariage.com/topic/254747-;-trace-and-;-assert-not-working-with-altirramads-under-wine/)

**MAME**
- Debugger expression language (docs 0.289): C operators, memory accessors (`b@`, `w!`; `@` suppresses side effects, `!` keeps them), address-space and device targeting (`maincpu:…`), and functions such as `if`, `bit`, `s8`… — [docs.mamedev.org/debugger](https://docs.mamedev.org/debugger/index.html)
- A cc65 Apple II developer, writing in 2023: the MAME debugger "works correctly but is really limited for Apple II development". It cannot import symbols and "does not track memory banking", so you cannot tell your own code from ROM or another Language Card page. He wrote **a2trace** to post-process MAME traces with cc65 `.dbg` files: symbol and source annotation, indirect-Y resolution, stack-imbalance detection, a **callgrind** profile for KCachegrind, and cycle counts between symbols. It is limited to apple2enh and is confused by IIe ROM stack tricks — [colino.net a2trace (2023-08-17 archive URL)](https://www.colino.net/wordpress/archives/2023/08/17/a-debugger-help-for-cc65-apple-ii-programs-and-mame/), [a2trace page](https://colino.net/wordpress/?p=5665)
- MAME's **source-level debugging** is still a preview: an unofficial build covering only the 6809 (CoCo / Dragon), with its PR #13444 "under evaluation" — [MAME source-debugging preview](https://dave-br.github.io/mame-source-debugging-preview)

**AppleWin (the Apple II reference debugger)**
- It has symbol tables Main / User / Source loaded from ACME and Merlin symbol files, `SOURCE` to load Merlin source (optionally as symbols or bytes) with a split source view, `BPA` register-conditional breakpoints, `BPX` with address, symbol or expression ranges, memory search with wildcards and Apple high-bit text, numbered result references (`@n`), ten bookmarks, mini memory views, and a hex calculator — [AppleWin Intro_To_New_Debugger.htm](https://git.applefritter.com/Apple-2-Tools/AppleWin/raw/branch/master/web/Intro_To_New_Debugger.htm)
- `profile` counts cycles between two breakpoints. A cheat sheet notes that conditional breakpoints are documented in F1 help but not in the in-debugger help (v1.29.3.0, © 2020) — [6502disassembly.com/applewin-dbg](https://6502disassembly.com/applewin-dbg.html)
- **"Debugger breakpoint card" PR #1441**, merged **2025-10-18**, for "AppleWin-Test regression debugger breakpoint tests". Its commands are issued by reads. Exact soft switches not verified — [AppleWin PR #1441](https://github.com/AppleWin/AppleWin/pull/1441)

**microM8 (Apple II)**
- A browser-based "time-warping reverse debugger": rewind to just before a fault, then trace or step forward. It has trace recording, speed controls, soft-switch toggles, and a **memory heatmap** of reads and writes per bank (added in 2019), and covers 6502, 65C02 and Z80 — [paleotronic 2018-10-04](https://paleotronic.com/2018/10/04/going-back-in-history-to-swat-bugs-microm8s-new-web-based-time-bending-debugger/), [2019-07-20 update](https://paleotronic.com/2019/07/20/microm8-update-back-to-the-debugger/)

**Other Apple II / IIgs emulators**
- **Crossrunner** (IIgs, 1.0 announced 2023-12-28): claims source-level debugging "regardless of whether your program is written in assembly", C or Pascal, with a built-in ORCA environment and a scripting engine. The claim comes from a promotional article and is not verified — [callapple 2023-12-28](https://www.callapple.org/?p=72853)
- **GSSquared** v0.11.0 (2026-08-25): its debugger shows a chosen video page (hgr1, 80text1, SHR) as a thumbnail while stepping. An external **debug protocol** (`--debug`, AF_UNIX on Windows) mounts storage, captures text pages, gets and sets registers, and pastes text, with a Python `paste_text` wrapper "so agents can use it directly". v0.7.0 loads `.LBL` labels into traces — [callapple v0.11.0](https://www.callapple.org/?p=83329), [GSSquared search summary](https://www.callapple.org/?p=81496)
- **Clemens IIgs**: "instruction-level debugging with breakpoints and trace export" — [samkusin/clemens_iigs](https://github.com/samkusin/clemens_iigs)

### Mapping to POM2
| Feature (who has it) | POM2 |
|---|---|
| Expression language for conditions and watches (Mesen, MAME, AppleWin `BPX`) | **PARTIAL**: one register predicate against a constant, no memory operands, no `&&`. debugger-banks.md says expression evaluation is not implemented |
| Range watchpoints (VICE, Mesen, AppleWin `BPM addr,len`) | **PARTIAL**: one address per watch (the SDK's `watchAddresses(first,last)` does take ranges) |
| Trace logger to a file with a format (Mesen, MAME `trace`, Altirra) | **PARTIAL**: 256-step history, `--trace-brk` PC trace, OS-call trace. No streaming per-instruction trace file found |
| Access counters / heatmap / uninitialised-read (Mesen, microM8) | **ABSENT** |
| Code/Data Logger (Mesen) | **ABSENT** |
| Event viewer: soft-switch and IRQ events on the beam (Mesen) | **ABSENT** as a view. The data exists internally (`MemoryVideoLog`, `/slot-log`, interrupt load per frame) |
| Reverse debugging: rewind to before a stop (microM8, Altirra trace scrub) | **ABSENT**: a rewind ring exists, but rewind *clears* debugger measurements and nothing documents step-back |
| History folding of calls and loops (Altirra) | **ABSENT** (flat 256-step history) |
| Verifier: stack wrap, uninitialised reads (Altirra, Mesen) | **ABSENT** |
| Profiler (all) | **IN**: per bank and PC, top 20, plus interrupt load per frame. No callgrind export |
| Bank-aware breakpoints and symbols (the a2trace author's MAME complaint) | **IN**, and a real differentiator |
| Guest-triggered debug break / log port (AppleWin breakpoint card) | **ABSENT** (not found in docs) |
| Memory search for values with "changed / unchanged" filters | **POSSIBILITY** (RAM search panel, possibilities.md) |
| Video page thumbnail while stepping (GSSquared, AppleWin views) | Not checked in POM2's docs |

### Inferences
- Bank awareness is the Apple II-specific problem the community names: the a2trace author lists the lack of symbols and of bank tracking as MAME's limits. POM2 already solves both, so its effort should go into **cc65 `.dbg` import** and **expressions** on top of that base, not into the base itself.
- Of the absent items, **access counters / heatmap** and **file trace logging** are cheap if they ride the existing debugger hook (which the docs say already runs profiling and history). **Reverse debugging** is the most distinctive, because POM2 already has the rewind ring. It does not yet reconcile it with the debugger, and "rewind clears measurements" means this is a design job, not a quick join.

### Gaps
- Mesen2/MesenCE-specific docs for CDL and access counters could not be confirmed. The pages found are Mesen 1 / Mesen-S era and may differ in menu names.
- AppleWin's trace-file (`TF`) command and the full 2024-2026 debugger changelog could not be read: the changelog fetch timed out.
- The microM8 web-debugger help page failed TLS verification. Its features come from Paleotronic's own blog posts (2018, 2019).
- Apple2TS: no source found on its debugger.

---

## 2. Remote debugging protocols and IDE integration (DAP, GDB stub, VICE binary monitor)

### Takeaway
On the C64, the **VICE binary monitor** is the de facto remote protocol, and VS Code extensions (VS64) build source-level debugging on it. On the Apple II, **no VS Code debug adapter that drives an Apple II emulator was found**: dfgordon's Merlin extension only moves code to and from AppleWin through save states, and RPW's emulator lives inside VS Code itself. MAME's gdbstub does list `m6502`/`w65c02`, but in practice its 6502 source-level path is a personal LLDB setup. **A remote debug protocol (DAP, or a GDB stub) is an open gap in the Apple II ecosystem that POM2 could fill.**

### Cited Findings
- **VICE binary monitor**: a dedicated socket (`-binarymonitor`), STX + API version 0x02 framing, request IDs, and command types for checkpoints (set / list / toggle / **condition**), memory get/set by memspace, registers, snapshot dump/undump, advance instructions, execute-until-return, keyboard feed, **display get**, palette, autostart, banks available, **CPU history**. Asynchronous events (stopped, resumed, JAM, checkpoint hit) carry request ID 0xffffffff — [VICE manual ch. 13](https://vice-emu.sourceforge.io/vice_13.html)
- **VS64** (VS Code, v2.6.2, around mid-2025 going by the asset path — an inference): supports ACME, KickAssembler, cc65, LLVM-MOS, Oscar64 and BASIC. It debugs through a **built-in 6502 emulator** or through **VICE over the binary monitor** (VICE ≥ 3.7 recommended because that interface is stable), with source-level debugging for cc65, LLVM-MOS and BASIC. The ELF/DWARF type information from LLVM-MOS is "not handled yet" — [VS64 marketplace](https://marketplace.visualstudio.com/items?itemName=rosc.vs64)
- **Emulicious Debugger** (GB/SMS etc.) is listed among the official Debug Adapter Protocol implementations — [DAP adapters list](https://microsoft.github.io/debug-adapter-protocol//implementors/adapters/)
- `vscode-cc65-debugger` (empathicqubit) is described by an aggregator as cc65 debugging with VICE or Mesen. Apple II support was not confirmed — [relatedrepos listing](https://relatedrepos.com/gh/empathicqubit/vscode-cc65-debugger)
- **dfgordon's `vscode-language-merlin6502`**: Merlin 8/16/16+/32 diagnostics and completions, with a2kit behind it. Its AppleWin integration is **save-state based**: insert source from a state, and the reverse. No debugger link was found — [dfgordon/vscode-language-merlin6502](https://www.github.com/dfgordon/vscode-language-merlin6502)
- **RPW A2** (VS Code): an emulator inside VS Code (II+ and unenhanced IIe, partial Mockingboard, snapshots and rewind) and a file-system provider for `.dsk/.do/.po/.2mg/.hdv`. Debugging is delegated to the separate "RPW 65" extension. Undated, © 2026 — [seanahan5000/rpw-a2](https://github.com/seanahan5000/rpw-a2)
- **MAME gdbstub**: the `gdbstub` *plugin* supports only i386. The `-debugger gdbstub` *option* is broader. Its register-map table (master, last commit **2026-11-01**) lists `m6502`, `m6507`, `m6510`, `m65ce02`, `w65c02`, `w65c02s`, `rp2a03`, `z80`, `m6809`… — [MAME gdbstub plugin doc](https://docs.mamedev.org/plugins/gdbstub.html), [`debuggdbstub.cpp` @ master](https://github.com/mamedev/mame/blob/master/src/osd/modules/debugger/debuggdbstub.cpp) (fetched and grepped 2026-11-18)
- llvm-mos: a repository guidance file describes LLDB plus MAME (`zbcm6502` machine, GDB stub on port 23946) for source-level debugging, but it looks like a personal fork setup. `sim6502` (mrk-its) runs llvm-mos ELF files with an LLDB `gdb-remote` server — [search summary](https://github.com/mrk-its/sim6502)
- The cc65 docs on emulator debugging: label files for VICE's monitor (`ll`), and "Source level debugging is not available" — [cc65 debugging.html](https://cc65.github.io/doc/debugging.html)

### Mapping to POM2
| Feature | POM2 |
|---|---|
| Remote debug protocol (VICE BM / GDB RSP / DAP) | **ABSENT**. The HTTP server has no breakpoint, step or event endpoint, and no backlog item names DAP or GDB |
| Stopped / resumed push events | **ABSENT** (HTTP is request/response) |
| cc65 `.dbg` source and line import | **ABSENT** (stated in debugger-banks.md). `.p2map` exists but **no assembler emits it**: it needs a converter |
| LLVM-MOS ELF/DWARF line tables | **ABSENT** |
| Merlin / ACME source loading (AppleWin `SOURCE`) | **ABSENT** as a native import (symbols only) |

### Inferences
- POM2's `.p2map` is in effect a target format with **no producer**. A small `ca65 .dbg → .p2map` converter, or a native `.dbg` reader (cc65 `.dbg` carries files, lines, spans, segments and scopes), would turn the existing Source panel into real cc65 source-level debugging. Of all the items here this is the best value for its size.
- **DAP vs GDB RSP vs VICE BM.** A GDB RSP stub gets LLDB and llvm-mos at once, but RSP has no notion of Apple II banks or soft switches. A **DAP server** gets VS Code (and through it Neovim and others) with source maps, and can carry bank qualifiers in custom requests. A VICE-binary-monitor-compatible endpoint would let VS64-style tools attach, but its memspaces are C64-specific. Inference: DAP is worth it **only after** `.dbg` / `.p2map` import gives it source lines to show. Without those, a DAP session is just a remote disassembly view.
- MAME's gdbstub lists `m6502` and `w65c02` but **not** `m65c02`. If MAME's enhanced //e and //c use the `m65c02` device (not verified here), its GDB route would not cover the most common Apple II targets. That would leave the 65C02 Apple II with no GDB-capable emulator at all. **Unverified; check the device names in MAME `apple2e.cpp` before using this as an argument.**

### Gaps
- No DAP adapter for any Apple II emulator was found. The absence was not exhaustively verified: no search was made of the VS Code marketplace for "Apple II debug".
- Whether MAME's Apple II drivers can actually be driven by `-debugger gdbstub` was not tested.
- The empathicqubit README was not read.

---

## 3. Toolchains Apple II developers use, and the integration they expect

### Takeaway
The Apple II toolchain in 2023-2026 is **cc65/ca65** (the `.dbg` debug-info format), **Merlin** (Merlin 32, with the dfgordon VS Code extension and a2kit), **ACME**, an emerging **llvm-mos** (ELF/DWARF; Apple II is still an unofficial target), and **CiderPress II / AppleCommander / a2kit** for disk images. The integrations they expect: import symbols and lines from the toolchain's own output, inject a built binary into a disk or memory, and relaunch fast.

### Cited Findings
- **cc65**: `ca65 --dbgfile` produces `.dbg` files that Mesen imports or auto-loads — [Mesen CC65 integration](https://mesen.ca/docs/debugging/debuggerintegration.html). a2trace consumes the same `.dbg` for Apple II — [a2trace](https://colino.net/wordpress/?p=5665)
- **llvm-mos**: Altirra (4.40, 2025-12-31) reads **DWARF5 from LLVM-MOS `.elf`** — [Altirra](https://virtualdub.org/altirra). No official Apple II platform entry in the llvm-mos SDK; an "apple-ii-port-work" repo is building one — [TheHans255/apple-ii-port-work](https://github.com/TheHans255/apple-ii-port-work), [llvm-mos-sdk releases](https://github.com/llvm-mos/llvm-mos-sdk/releases)
- **Merlin**: AppleWin loads Merlin and ACME symbol files and Merlin source (`SOURCE`) — [AppleWin debugger intro](https://git.applefritter.com/Apple-2-Tools/AppleWin/raw/branch/master/web/Intro_To_New_Debugger.htm). The dfgordon Merlin extension uses a2kit (a limited Merlin assembler covering the 6502 through the 65816) — [vscode-language-merlin6502](https://www.github.com/dfgordon/vscode-language-merlin6502)
- **CiderPress II**: a cross-platform .NET 8 CLI (`cp2`) plus GUI. v1.2 added MOOF support, BinSCII decoding in the CLI, and fixes for malformed ProDOS volumes; v1.2.1-dev2 fixes GCR 3.5" formatting in WOZ/MOOF. Exact dates not confirmed — [callapple v1.2](https://www.callapple.org/software/ciderpress-ii-version-1-2-released/), [fadden/CiderPress2 releases](https://github.com/fadden/ciderpress2/)
- MCP tools for the C64 bundle **assembler + tokenizer + emulator**: `mcp-c64` assembles with 64tass, tokenizes with petcat, and runs in VICE — [cliffhall/mcp-c64](https://github.com/cliffhall/mcp-c64). apple2-mcp includes `tokenize`, `inject_tokenized_basic`, `create_disk`, `save_file_to_disk`, `load_binary` — [benj-edwards/apple2-mcp](https://github.com/benj-edwards/apple2-mcp)

### Mapping to POM2
| Expectation | POM2 |
|---|---|
| Label import (VICE / cc65 `.lbl`, AppleWin, EQU) | **IN** |
| cc65 `.dbg` import (symbols, lines, scopes) | **ABSENT** |
| llvm-mos ELF/DWARF | **ABSENT** |
| Merlin / ACME source listing as source view | **ABSENT** (`.p2map` needs a producer) |
| Put a built file into a disk image | **IN** via host tools (`pom2_dos33 put`, `pom2_prodos put`, `pom2_disk boot`), with AppleSingle unwrapping, the `#TTAAAA` tags and Applesoft tokenization |
| Load a binary into RAM and run it | **IN** (`--load addr:file`, `--run`, `POST /mem` ≤ 4096 bytes, `POST /cpu`) |
| Hot reload (watch the build output, reinject, keep the machine state) | **ABSENT** as a feature. Can be scripted over HTTP, but `POST /mem` caps at 4096 bytes per call and refuses `$C000+` / LC writes |
| Write into a *mounted* disk from the host while running | The external-change guard (`media_external_change`) diverts the guest's copy instead, by design |

### Inferences
- A "dev loop" verb, e.g. `POST /load {path, addr, bank, run}` or a headless `--watch build/out.bin`, would remove the 4096-byte chunking and the LC/aux limits for developer use, while keeping the loopback fence.
- `.dbg` import probably helps more Apple II developers than DWARF today: cc65 is the established Apple II C/asm toolchain and llvm-mos's Apple II target is unofficial. Altirra supporting both is the model.

### Gaps
- Prog8, Millfork, KickAss and dasm Apple II usage was not researched: no source was found within budget. KickAss is C64-centric.
- Merlin 32 and AppleCommander 2024-2026 release state was not checked.
- Applesauce (a flux-capture tool) is a preservation tool, not a dev toolchain. It was not researched.

---

## 4. Scripting, automation, MCP, headless CI testing, TAS, RetroAchievements

### Takeaway
2025-2026 brought a burst of **MCP servers for 6502 emulators**, including **two for the Apple II**: an MCP server inside AppleWin (open PR, 2026-09-14) and apple2-mcp over the Bobbin emulator. POM2's loopback HTTP server is already close in function, but it does not speak MCP and exposes no debugger. Lua scripting (MAME, Mesen) remains the standard for in-emulator automation. RetroAchievements supports the Apple II **only through RAppleWin**.

### Cited Findings
- **AppleWin MCP** (PR #1519, opened **2026-09-14**, open and unmerged when fetched, no maintainer review): MCP streamable-HTTP at `http://127.0.0.1:6502/mcp` (`-mcp[=port]`). It reads the text screen and takes screenshots, types keys (`type_text`, `press_keys`, `wait_for_text`), reads and writes memory, inserts and ejects disks, saves and loads state, and **runs debugger commands**. It is loopback only, refuses GET, and rejects a foreign Origin. A fork publishes builds (`v1.32.0.0-mcp`) — [AppleWin PR #1519](https://github.com/AppleWin/AppleWin/pull/1519), [XekriRedmane release](https://github.com/XekriRedmane/AppleWin/releases/tag/v1.32.0.0-mcp)
- **apple2-mcp** (Bobbin, II+ / IIe, Python): peek/poke/load_binary, text and all-graphics-mode screen reads, run_basic / run_and_capture, BASIC tokenization and injection, create_disk / disk_catalog / save_file_to_disk, registers, BASIC pointers, and a "knowledge base" of techniques. Undated, © 2026 — [benj-edwards/apple2-mcp](https://github.com/benj-edwards/apple2-mcp)
- **barryw/vice-mcp**: VICE with a built-in MCP server. It has roughly 66 tools, including run-until address or cycle, **conditional checkpoints with ignore counts**, a **coverage map**, chip state, snapshots, screenshots as base64, input, and a cycle stopwatch. Requests are serialised on the emulator thread, with optional bearer auth. Per-instruction tracing and `GET /events` streaming are "not yet done" — [barryw/vice-mcp](https://github.com/barryw/vice-mcp). Other C64 MCP servers: [simen/vice-mcp](https://glama.ai/mcp/servers/@simen/vice-mcp) (over the binary monitor), [chrisgleissner/c64bridge](https://github.com/chrisgleissner/c64bridge) (real C64 Ultimate or VICE), [CTalkobt/sim6502](https://github.com/CTalkobt/sim6502) (a simulator with an MCP interface)
- **mesen-agent**: a headless agent toolkit with JSON Lines output, documented exit codes, Lua asserts and a shipped agent skill — [atonamy/mesen-agent](https://github.com/atonamy/mesen-agent)
- **MAME Lua**: `-autoboot_script` with `autoboot_delay`, and an interactive console plugin. `-aviwrite` writes uncompressed AVI (audio + video); `-wavwrite` writes audio only — [MAME Lua docs](https://docs.mamedev.org/luascript/index.html), [search summary of MAME guides](https://mirrors.arcadecontrols.com/easyemu/mameguidenew/options/22a.html)
- **Headless 6502 testing**: cc65's **sim65** has no memory-mapped I/O and paravirtualises `exit/open/close/read/write` to the host; it generates no IRQ/NMI — [sim65 users guide](https://cc65.github.io/doc/sim65.html). **6502_test_executor** unit-tests cc65-based assembly cross-platform — [AsaiYusuke/6502_test_executor](https://github.com/AsaiYusuke/6502_test_executor). **8bitdev** runs pytest over py65 — [0cjs/8bitdev](https://github.com/0cjs/8bitdev)
- **TAS**: BizHawk's Apple II core is a modified **Virtu**, approved for TASVideos submissions since BizHawk 1.10.0. Users report Virtu Disk II timing issues — [tasvideos.org/Bizhawk/AppleII](https://tasvideos.org/Bizhawk/AppleII)
- **RetroAchievements**: the RA docs list **RAppleWin** as the only hardcore-compliant Apple II emulator, and the Apple IIGS is not mentioned (page undated, "last edited 30 days ago") — [RA docs: emulator support](https://docs.retroachievements.org/general/emulator-support-and-issues.html). A community table gives console ID 38 — [meleu table](https://meleu.github.io/gh-actions/Emulator-Support-and-Issues). The retroachievements.org game list returned HTTP 403, so the game count is unverified.

### Mapping to POM2
| Feature | POM2 |
|---|---|
| Loopback control API | **IN** (HTTP + token + rebinding fence, arguably more hardened than AppleWin's PR) |
| MCP protocol endpoint (JSON-RPC `/mcp`, tool schemas) | **ABSENT** natively (DEV.md mentions an external "MCP driver") |
| Debugger over the API: breakpoints, run-until, step, symbols | **ABSENT** over HTTP. `pom2_headless --until` covers the batch case |
| `wait_for_text` / run-until-screen-condition | **ABSENT** as a verb (`/screen/text` polling only) |
| Headless runner with exit codes | **IN** (`pom2_headless` 3/4/5) |
| Machine-readable output (JSON Lines summary) | **PARTIAL** (`--registers` prints one line; no JSON summary documented) |
| In-emulator scripting (Lua / Python) | **ABSENT** (C++ SDK only; "No C API and no language bindings") |
| Guest-side test assertions / paravirtual exit (sim65-style, AppleWin breakpoint card) | **ABSENT** |
| Coverage map (vice-mcp) / CDL | **ABSENT** |
| Input movies / TAS | **ABSENT** (rewind exists; no input-log record/replay documented) |
| RetroAchievements | **POSSIBILITY, deferred** (possibilities.md: needs RA approval, and hardcore forbids rewind, state loads and `POST /mem`) |

### Inferences
- POM2 already has most of the *plumbing* the two Apple II MCP projects provide (keys, memory, disks, state, screen text, screenshots). An **MCP façade** over the existing routes, plus debugger verbs (set/clear breakpoint, run-until, step, read symbols, and a `wait_for_text`) would match or beat AppleWin's PR. POM2's security model (token, Host fence, no CORS, 429 brake) is ahead of the AppleWin PR's Origin check.
- A **paravirtual "test port"** (a slot card or soft switch that guest code writes to in order to log, assert or exit, like sim65's exit or AppleWin's breakpoint card) would let developers run their own Apple II unit tests under `pom2_headless` in CI, on real Apple II hardware semantics rather than sim65's no-I/O machine. Nothing found offers that for the Apple II with full hardware.
- Lua is the community default (MAME, Mesen), but POM2's own conventions (`ThreadGuard`, lock discipline) make embedding a scripting VM a larger change than an MCP façade. Inference: MCP/HTTP first; Lua only on a named need.
- RetroAchievements: RAppleWin holds the Apple II slot alone. A second hardcore emulator would need RA approval and would conflict with POM2's rewind and `POST /mem` (already noted in possibilities.md). Low value per cost.

### Gaps
- The full tool list of the AppleWin MCP PR was not read: `source/MCP/README.md` returned 404 on the fork's master. The exact debugger verbs are unknown.
- apple2-mcp and mesen-agent creation dates are unknown (no date on their pages).
- Whether BizHawk is still maintaining or replacing the Virtu Apple II core in 2025-2026 was not checked.

---

## 5. Recording and sharing: video/GIF, audio WAV/VGM/YM, screenshots

### Takeaway
MAME (`-aviwrite`, `-wavwrite`) and mesen-agent (AVI, WAV) record video and audio. **No Apple II emulator was found that exports Mockingboard music as VGM or YM**, although the VGM format supports the AY-3-8910 and Apple II chiptune players consume YM register dumps. POM2 has palette-documented PNG screenshots but no video/GIF or audio capture in its docs.

### Cited Findings
- MAME `-aviwrite` (uncompressed AVI, video + audio) and `-wavwrite` (audio) — [MAME options guide](https://mirrors.arcadecontrols.com/easyemu/mameguidenew/options/22a.html)
- mesen-agent CLI: screenshots, **AVI video, WAV audio** — [atonamy/mesen-agent](https://github.com/atonamy/mesen-agent)
- VGM: header offset 0x74 holds the AY8910 clock, 0x78 the chip type (AY8910, AY8912…), 0x79 the AY flags. A forum code snippet maps opcode 0xA0 to AY8910 writes, and v1.71 supports only **two** AY chips (one Mockingboard's worth; a Phasor has four) — [VGM Specification (vgmrips wiki)](https://vgmrips.net/wiki/VGM_Specification), [vgmrips forum](https://vgmrips.net/forum/viewtopic.php?p=9046)
- dos33fsprogs' chiptune player: YM files are raw AY register dumps taken every 50 Hz, played on a Mockingboard (AppleWin works for playback) — [dos33fsprogs README.chiptune](https://git.applefritter.com/Apple-2-SW/dos33fsprogs/src/branch/master/music/chiptune_player/README.chiptune)
- No AppleWin VGM export found in its `Mockingboard.cpp` — [search summary over AppleWin source](https://git.applefritter.com/Apple-2-Tools/AppleWin/src/tag/v1.31.0.2/source/Mockingboard.cpp)

### Mapping to POM2
| Feature | POM2 |
|---|---|
| PNG screenshot with machine, monitor and CRT metadata | **IN** (UI-012, completed 2026-11-06) |
| Screenshot over API | **IN** (`/screen.ppm`) |
| Video / GIF capture | **ABSENT** (no doc hit) |
| Audio output capture to WAV | **ABSENT** (WAV appears only for cassette, drive and printer samples) |
| Mockingboard → VGM / YM register log | **ABSENT** |
| Cassette output as WAV/ACI | **IN** |

### Inferences
- A **VGM/YM export** fits POM2 well. The AY register writes already travel CPU → audio as `emuCycles`-stamped commands (CLAUDE.md § conventions; `AyPsgSynth.h`), so a logger at that seam gets cycle-exact timing for free. A Mockingboard's two AYs fit VGM 1.71's two-chip limit; a Phasor's four do not, so YM-per-chip or a VGM extension would be needed there. **Nothing comparable was found in another Apple II emulator**, which would make it a differentiator for demo and music authors (French Touch-style productions).
- Video capture: GIF or MP4 from the pre-CRT framebuffer (as PNG does) is cheap. Recording post-CRT output means reading back GPU frames. Either way, encoding must stay off `stateMutex` (CLAUDE.md lock rule).

### Gaps
- Whether AppleWin, microM8 or Virtual ][ record video in 2026 was not verified.
- The exact VGM 0xA0 operand layout (and whether the second chip is addressed by a high register bit or by 0xA1) was not read from the primary spec text.

---

## Summary: most valuable ABSENT items (ranked by value per cost, inference)

1. **cc65 `.dbg` import** (and/or a `ca65 .dbg → .p2map` converter): the Source panel exists but nothing produces `.p2map`. Mesen, Altirra and a2trace all read `.dbg`. *Small to medium.*
2. **MCP façade plus debugger verbs on the existing HTTP server** (breakpoint set/clear, run-until, step, symbol lookup, `wait_for_text`): two Apple II MCP projects appeared in 2026, and POM2's server is already hardened. *Medium.*
3. **Expression conditions and range watches** (memory operands, `&&`/`||`, masks; the MAME / Mesen syntax as the model). *Medium.*
4. **Access counters / memory heatmap / uninitialised-read, and a CDL**, banked (a natural fit with POM2's bank model). *Small to medium.*
5. **File trace logger** with format string and bank, plus a **callgrind profile export** (a2trace already shows Apple II developers want KCachegrind). *Small.*
6. **Paravirtual test port** (guest log/assert/exit) so `pom2_headless` becomes a 6502 unit-test runner on real Apple II hardware. *Small.*
7. **Mockingboard VGM/YM export**: no Apple II emulator was found doing it. *Small to medium.*
8. **Reverse debugging** (step back / rewind to before a breakpoint), joining the rewind ring to the debugger, as microM8 and Altirra do. *Medium to large; needs a design for "rewind clears measurements".*
9. **DAP server**: worth it only after item 1. *Medium to large.* A GDB RSP stub is cheaper but bank-blind.
10. **Event viewer** (soft-switch, IRQ and slot events on the beam raster): data already logged internally. *Medium.*

Lower priority / deferred: Lua or Python scripting (C++ SDK policy says no bindings), input movies / TAS, RetroAchievements (deferred in possibilities.md), video/GIF capture.

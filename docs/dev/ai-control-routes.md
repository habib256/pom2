# AI control server: routes

What each HTTP route takes and returns. Authentication, path fence, limits and threading: [ai-control-server.md](ai-control-server.md).

Files: `src/AiControlServer.cpp` (the routing is what is served), `src/AiControlServer.h` (compact overview), `src/AiControlServer_Printer.cpp`, `src/AiControlServer_Program.cpp`, `src/ProgramLoad.h`, `src/SessionDebugger.h`.

JSON successes include `"ok":true`; failures `"ok":false` and an `error` string. Add
`-H 'X-POM2-Token: YOUR_TOKEN'` when a token is configured.

```sh
curl http://127.0.0.1:6503/status
curl 'http://127.0.0.1:6503/mem?addr=768&len=16&bank=cpu'
curl -X POST 'http://127.0.0.1:6503/mem?addr=768&bank=main' \
  -H 'Content-Type: application/json' -d '{"data":"A90060"}'
curl -X POST http://127.0.0.1:6503/disk/sync
curl --fail http://127.0.0.1:6503/screen.ppm -o screen.ppm
```

| Route | Verb(s) | Does |
|---|---|---|
| `/status` | GET | profile, cpu_mode, mode, cycles_per_frame, CPU regs, `disks` (Disk II only), `block_storage` (block images), `floppy_storage` (floppy persistence) |
| `/disk/sync` | POST | flush mounted HDV/CFFA/SmartPort block images and every mounted 5.25"/3.5" floppy; waits for host-file commits, HTTP 500 on failure; no body required |
| `/cpu` | GET / POST | register dump / set any of `pc` (0-65535), `a`,`x`,`y`,`p`,`sp` (0-255); all supplied values are validated before any changes, a bad one is a 400 |
| `/mem?addr=N&len=N[&bank=main\|aux\|cpu]` | GET | hex read, length 0–4096, clipped at `$FFFF` |
| `/mem?addr=N[&bank=main\|aux]` | POST | `{"data":"A90060"}` writes RAM bytes below `$C000`; rejects `cpu`, unknown banks and writes crossing into I/O/ROM |
| `/reset` | POST | `{"kind":"soft\|hard\|cold"}`, the verbs of [the machine reference](../machine-reference.md#reset-architecture). An empty body or `{}` means hard; a body with no readable `kind` (`{'kind':'soft'}`, `kind=soft`) is a 400 |
| `/keyboard` | POST | `{"text":…}` / `{"raw":…}` → the paste queue (below) |
| `/disk`, `/eject` | POST | insert / eject by `{slot, drive, path}` (below) |
| `/snapshot/save`, `/snapshot/load` | POST | the save path **must** end `.pom2snap` so an agent cannot clobber an unrelated file; load magic-byte-checks the blob |
| `/session/save`, `/session/load` | POST | `{"path":"game.pom2session"}` plus options (below) |
| `/program/load` | POST | load a program file, optionally on top of a session, and run it (below) |
| `/speed` | POST | `{"cycles_per_frame":N}` (1–2000000) or `{"preset":"1x\|2x\|4x\|8x\|max"}`. Host pacing; 1x to 8x follow active PAL/NTSC timing, `max` is 1 000 000 cycles/frame, the CLI's `--cpu-max` |
| `/screen.ppm` | GET | binary PPM of the live framebuffer (below) |
| `/screen/text` | GET | JSON of motherboard text RAM (below) |
| `/mouse` | POST | `dx`/`dy` clamp to ±127/call; `x`/`y` override the corresponding delta as 8-bit counters, `btn` sets the button; `reset` is accepted and does nothing. Deltas start from the controller's live host pointer (`lastHostMouseLocked`, the one counter the GUI also feeds; the button comes from the same live state), so the two never fight. Supports both Mouse Cards and the //c IOU mouse |
| `/printer-port[?slot=N]` | GET / POST | the printer side of one slot, or of every `ssc`/`grappler`/`grappler1`/`pic` slot / `{"slot":N,"set":"k=v,…"}`, the `--printer-port` option language |
| `/slot-log?slot=N` | GET / POST | drain slot N's bus-access log / `{"slot":N,"enable":1[,"capacity":C]}` (capacity 1-4194304) or `{"slot":N,"enable":0}` |
| `/printer/spool?slot=N[&from=K]` | GET | bytes the card in slot N sent its printer since byte K (hex), plus the next cursor; see [printer-detection § 12](../printer-detection.md#12-pom2s-controls-cli-http-library) |
| `/mcp` | POST | docs/dev/debugger-mcp.md § MCP debugger workflow |
| `/debug/<verb>`, `/debug/stack` | POST, GET | `pause`, `continue`, `step`, `step_over`, `step_out`, `run_until`, `step_back`, `run_back`: docs/dev/debugger-mcp.md § MCP debugger workflow; banks: [debugger-banks](../debugger-banks.md) |

## `/mem` banks

- `main` and `aux` are the raw arrays. `cpu` is the 6502's view (`peekCpuView`: paging and the LC
  latches resolved, no side effect), the only spelling that reaches Language-Card RAM, since the
  raw main array holds the ROM image at `$D000-$FFFF`.
- An unknown bank is a 400. POST refuses `cpu`: a write is bank-explicit by design.
- POST stores with `writeRamUnchecked` (or into `auxDataMutable()` with `bank=aux`), never through
  `memWrite`, so 80STORE/RAMWRT cannot reroute a poke.

## `/disk`, `/eject`, `/disk/sync`

- They drive the **primary** (lowest-slot) Disk II, drives zero-based (0/1). `slot` may be omitted;
  when given it must match that card's real slot (validated and echoed back). They do not mount
  generic Sony/SmartPort bays.
- `/eject` on a bay with no medium answers 400 and leaves the rewind ring alone.
- `/disk/sync` covers block and floppy image persistence; it does not enable host-folder
  synchronization or write detached session disks to files.

## `/session/save`, `/session/load`

Save captures the supported machine/media bundle atomically, with the debugger's state and the run
state. Load reconstructs profile, firmware and cards after detached validation; desktop loads use
the UI owner-thread queue. Limits: [session format](../session-format.md).

| Option | On | Effect |
|---|---|---|
| `"omit_paths":true` | save | no source paths recorded |
| `"reopen_disks":true` | load | the recorded files swapped back in, held; the reply carries `"reopened":N,"kept":[…]` |
| `"debugger":"auto\|keep\|replace"` | load | `SessionDebugger.h`; the reply always carries `"notes":[…]` |
| `"stopped":true\|false` | load | how it ends, else the session's recorded run state (RUNSTATE); the reply carries `"stopped"` |

## `/program/load`

The CLI's `--session-load … --load … --run …` in one request, the worker held between the steps
(`MachineHold`, `ProgramLoad.h`).

```
{"path":"PART5#066000"[,"addr":N][,"bank":"lc2"][,"session":"part4.pom2session"][,"reopen_disks":true]
 [,"mount":{"slot":6,"drive":0,"path":"demo.dsk"}][,"debugger":"auto|keep|replace"][,"run":N][,"stopped":true|false]}
```

- No `addr`: the name's `#06AAAA` tag.
- `bank` (main, auxN, lcN, auxNlcN; `DebugBank::parse`) writes that bank's physical cells whatever
  is mapped (`ProgramImage::bank`, `DebuggerPatch.h`) and is echoed in the reply. Any other bank,
  or a span outside it, is a 400.
- `run` sets the PC. With `"stopped":true` the machine is left stopped there (the CLI's
  `--run N --stop`). Without `run`, `stopped` decides how the load ends, else the session's
  recorded run state; with none of the three, the machine resumes its previous mode.
- `reopen_disks` reopens the session's recorded files, all but the drive `mount` names, and adds
  `"reopened"`/`"kept"` to the reply.
- `mount` (the shape of `/disk`, drive 0-based) swaps that drive's disk after the restore, through
  the same owner-thread mount as `--session-load s --mount sNdM:x` (`mountSessionDrive`). The
  top-level keys are read with the `mount` object blanked out, the JSON reader being flat.
- The reply carries `"stopped"` and ends with `"notes":[…]` (what the session load did with the
  debugger).
- Both paths are read-fenced. Everything is validated and the file read before the machine is
  touched; a failure resumes it as it was.

## `/keyboard`

Accepts nonempty `text`, `raw`, or both (text is queued first).

- `text` follows clipboard normalization: CR/LF/CRLF become CR, controls below `$20` other than
  CR/tab are dropped, supported UTF-8 characters are transliterated, II/II+ lowercase folds to
  uppercase.
- `raw` is a JSON string of key bytes, not hexadecimal: masked to 7 bits, with no text filtering,
  line-ending normalization or case folding.
- Both share the paste capacity of 4096 pending characters, including the occupied latch, and may
  truncate. `queued` in the reply counts accepted output characters (zero is possible when full),
  not what the guest consumed. Clearing the strobe lets the next `$C000` read promote a queued
  character.

## `/screen/text`

Needs no renderer. Fields: `ok`, `source: "apple_text_memory"`, `text` (JSON-escaped ASCII),
`columns` (40/80), `rows` (24/4/0), `first_row` (zero-based, 20 in mixed mode, otherwise 0), `page`
(1/2, the resolved video page). Rows end in `\n`, trailing spaces removed, blank rows preserved;
pure graphics returns `text: "", rows: 0`. The controller lock covers the RAM capture and is
released before socket I/O.

The decoder also serves File → Copy screen text and headless `--screen-text` (`--text-dump`
alias). It uses video aux bank 0, not the CPU's selected RamWorks bank. It is the current
motherboard text state, not OCR: custom character ROMs, video-card RAM and per-scanline mode
splits are out of scope, and MouseText is `?`.

## `/screen.ppm`

A P6 header, then width × height RGB triplets, no alpha. Read the dimensions from the header:
video modes and card displays differ. Window chrome and panels are excluded. OE-GPU composite mode
uses its CPU demodulation path for the capture. A missing attached display returns HTTP 503.

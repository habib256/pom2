# WebAssembly build

How the browser build is made, what it leaves out, and how it is tested and deployed.

Files: `build_wasm.sh`, `CMakeLists.txt` (`if(EMSCRIPTEN)`), `wasm/shell.html`, `wasm/serve.py`, `wasm/pinch_zoom.js`, `src/main.cpp`, `src/Pom2Build.h`, `.github/workflows/ci.yml`

Other pages: [persistence](wasm-persistence.md) · [links and embed](wasm-links.md) ·
[local files and sessions](wasm-files.md) · [payload](packaging-payload.md). User
view: [user guide](../USER-GUIDE.md).

## Driver

`build_wasm.sh` → `wasm/{index.html, POM2.js, POM2.wasm, POM2.data}` (untracked; the
template is `wasm/shell.html`, the dev server `wasm/serve.py`). Before updating
`wasm/` it checks that `build_wasm/` contains non-empty copies of `POM2.html`,
`POM2.js`, `POM2.wasm` and `POM2.data` and reads the list of separately downloaded
assets from the package manifest; if either check fails it exits before copying files
or starting the local server.

`wasm/shell.html`, `wasm/setup_link.js`, `wasm/browser_files.js`,
`wasm/pinch_zoom.js` and the generated `bundled_disks.js` are explicit `LINK_DEPENDS`
entries: editing one relinks the bundle, with no need to touch a C++ file. Serve the
rebuilt bundle when checking changes.

## Single-threaded by design

No `std::thread`, no `SharedArrayBuffer`, no COOP/COEP: it runs on any static host
(GitHub Pages, Cloudflare Pages, plain S3). The CPU worker is replaced by
`EmulationController::tickFrame()` called from the render loop in `main.cpp`
(`#ifdef __EMSCRIPTEN__`).

Audio goes through miniaudio's Web Audio backend, a ScriptProcessorNode, so the
callback runs on the main thread between frames. Hence a 2048-frame starting period
(4096 on mobile, 256 on the desktop; `AudioBufferPolicy.h`, a ladder climbed on late
callbacks), and jitter buffers (Mockingboard / Phasor `targetLag`) that add the
callback's own span.

## The canvas is the whole page

`wasm/shell.html` sizes it to the viewport (`100vw` × `100vh`), and `main.cpp` sets
the GLFW window to the canvas's CSS size at start-up and on every page resize
(`emscripten_set_resize_callback`), so ImGui's main viewport, and the DockSpace over
it, is the browser window. The backing store is in CSS pixels (no
`GLFW_SCALE_TO_MONITOR`).

## CMake flags

| Flag | Why |
|---|---|
| `-sUSE_GLFW=3 -sUSE_WEBGL2=1 -sFULL_ES3=1` | Emscripten ships GLFW3 + WebGL2 ports, so the ImGui GLFW/OpenGL3 backends link unchanged |
| `-sINITIAL_MEMORY=134217728` (128 MiB) `-sALLOW_MEMORY_GROWTH=1` | enough for a IIe with RamWorks III + a few mounted HDV images; grows on demand |
| `-lidbfs.js` `-sFORCE_FILESYSTEM=1` | the IndexedDB mount at `/persistent` ([persistence](wasm-persistence.md)) |
| `--preload-file …` | the manifest's payload, baked into `POM2.data`: the `wasm` ROMs, the samples, `fonts`, the named `pic/` files (photos, logos, `pic/credits/`, `pic/retro/`), `adtpro/`, `bundled_disks/` and the browser-only `floppyemu` |
| `-DPOM2_WASM_BUNDLE_DISKS=ON` | opt-in, local development only: appends `disks_3.5`, which the manifest denies, so `stage_data.sh --verify` rejects the result; `disks_5.4` + `hdv` are excluded, too large |

`pom2_headless` is skipped under Emscripten (the `if(NOT EMSCRIPTEN)` around its
`add_executable`): no TCP listener, no terminal.

**Asset resolution.** The CWD is `/`; the manifest preloads resources at `/roms`,
`/fonts`, `/pic`, `/bundled_disks`, `/adtpro` and `/floppyemu`, where ordinary
relative probes resolve through `ResourcePaths`. `/persistent` is not an extra ROM
search root, and preloading resources does not make later writes to their MEMFS paths
durable.

## Compiled-out sockets

`POM2_HAS_SOCKETS` (`Pom2Build.h`) is 0 only under Emscripten. The symbols stay
declared so every caller links; only the implementation degrades.

| Subsystem | Stub behaviour | Apple II side |
|---|---|---|
| Super Serial Card TCP listener (`SuperSerialTcpTransport.cpp`) | the TCP transport's `start` returns false + logs and `stop` only clears the flag, so `SuperSerialCard::startListening` returns false | ACIA still emulated: software can still PR#2 / read $C0A9; just no host network bridge |
| `AiControlServer` HTTP listener (`start`, `stopLocked`) | `start()` returns false; `stop()` no-op | None: a host-side control plane |

The network cards and FujiNet files carry the same guard. **Rule for editors of these
files**: guard host-socket code with `#if POM2_HAS_SOCKETS`, **not**
`#ifndef __EMSCRIPTEN__` (which assumes "not a browser therefore POSIX" and breaks
the Windows build); a new socket call has a no-socket branch returning a safe
sentinel (`false`/0/empty), not `#error`.

## CI and deployment

- `ci.yml`'s `wasm` job builds with `./build_wasm.sh`, checks the artifacts and runs
  `tools/wasm_persistence_smoke.mjs` and `tools/wasm_links_smoke.mjs` against Chrome.
- The persistence smoke checks text upload, //c audio-card presence, tab
  pause/resume, setting persistence and exact session reloads, including
  reconstruction from a different startup profile and source-free writable floppy/HDV
  media. It also imports and boots a NIB through the File menu, imports another
  same-name NIB into the empty second drive while paused, verifies that drive 1 is
  unchanged and that both media enter the session archive.
- The DOM/FS test `tools/browser_files_test.mjs` (ctest `browser_files`) covers
  bounds, cancellation, extension filtering, filename sanitization and
  upload-directory collisions.
- **The browser demo deploys from CI, not from the branch**: the `wasm` job stages
  the bundle it just built under `_site/wasm/` and the `pages` job ships it with
  `actions/deploy-pages` on every push to `main`, so
  `habib256.github.io/pom2/wasm/` is the commit it claims to be. No built copy is
  committed (38 MB of binaries a time: 39 commits of `POM2.wasm` had grown the packfile
  to 383 MiB); tracked `wasm/` sources are `shell.html`,
  `browser_files.js`, `setup_link.js`, `pinch_zoom.js` and `serve.py`, the staged
  outputs are `.gitignore`d.

**Trap when testing**: headless Chrome reports the page as `hidden`, so
`requestAnimationFrame` never fires and POM2's frame loop (CPU, render, persistence)
does not run at all. CDP `Emulation.setFocusEmulationEnabled {enabled:true}` fixes it.

## Known gaps

In `docs/backlog/wasm.md`: no touch input on mobile (GLFW3-EM doesn't synthesise
touch→mouse outside the canvas), WASM-002; audio worklet latency not tuned, WASM-003.

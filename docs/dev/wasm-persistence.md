# Browser persistence (IDBFS)

How settings and layout survive a page reload, and why the startup carries a watchdog.

Files: `src/ResourcePaths.cpp`, `src/PersistentFs.h`, `src/MainWindow_Session.cpp`, `src/main.cpp`, `wasm/shell.html`, `tools/wasm_persistence_smoke.mjs`

Three parts; missing any one breaks the build in a different way.

1. **Where** — `pom2::userConfigDir()` (`ResourcePaths.cpp`) returns `/persistent`
   under `__EMSCRIPTEN__` (an IDBFS mount made by the shell's preRun hook) and the
   platform config dir elsewhere. `Settings::resolveStorePath()` (`state.cfg`) and
   main.cpp's `imgui.ini` both go through it.
2. **When it becomes durable** — `PersistentFs.h`. A write to IDBFS lands in the
   mount's memory image and reaches IndexedDB only on `FS.syncfs(false, …)`. Writers
   call `markPersistentStateDirty()`; the frame loop calls `pumpPersistentState()`,
   which debounces to one flush per 2 s and never overlaps two.
   `flushPersistentStateNow()` skips the debounce for the page's
   `visibilitychange`/`pagehide`.
3. **Who calls the writer** — `MainWindow::persistSession()`
   (`MainWindow_Session.cpp`). The browser never destroys its MainWindow:
   `emscripten_set_main_loop_arg(..., simulate_infinite_loop=1)` unwinds `main()`
   without running the destructors of its locals, by design. The desktop calls it
   from `~MainWindow()`; the browser on a 10 s heartbeat and from
   `pom2_persist_now()` (exported `EMSCRIPTEN_KEEPALIVE`, wired to the page's
   lifecycle events). The heartbeat is affordable because `Settings::save()` skips a
   save whose content matches the last one it wrote.

`/persistent` also holds the automatic session checkpoints
([files and sessions](wasm-files.md)).

## Startup ordering and its watchdog

- `FS.syncfs(true, …)` is asynchronous, so the shell holds `run()` back with
  `addRunDependency` until the populate finishes; otherwise `Settings::load()` can
  read an empty mount.
- A callback that never fires would mean the dependency is never released and **the
  emulator never starts** (splash up, no frame; seen for real during testing). A 5 s
  watchdog releases it regardless.
- A populate that answers after the watchdog is **abandoned**, not merely ignored:
  IDBFS lists the mount before it opens the database, so a late answer would write
  every stored file over what the visit had written since. The shell wraps
  `IDBFS.storeLocalEntry` / `removeLocalEntry` for the populate's duration, and the
  watchdog makes them refuse.
- Moving the mount is not an option: the IndexedDB database is named after the mount
  point (`/persistent`), so a staging mount opens an empty store (reproduced in
  headless Chrome, 2026-12-20).

Pinned by the late visit in `tools/wasm_persistence_smoke.mjs`. How to drive the page
under headless Chrome: [WebAssembly build](wasm-build.md#ci-and-deployment).

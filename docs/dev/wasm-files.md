# Browser local files, drops and sessions

How a file from the visitor's computer reaches the browser build, with its limits, and what of it survives a reload.

Files: `src/BrowserFiles.h`, `wasm/browser_files.js`, `src/BrowserSessionStore.h`, `src/BrowserSessionStore.cpp`, `src/MainWindow_SessionFiles.cpp`, `src/MainWindow_DriveRack.cpp`

## The file selector

The numeric `BrowserFileKind` values are the C++/JavaScript callback contract:

| Kind | Limit | Virtual destination and use |
|---|---|---|
| `Text` (0) | 1 MiB | `/uploads/listing.txt`, consumed by the paste dialog |
| `Session` (1) | 32 MiB | `/uploads/import.pom2session`, validated and reconstructed before replacing the live machine; removed after the attempt |
| `Disk` (2) | 64 MiB | A fresh `/uploads/disk-N/` directory and sanitized filename, retained for mounted-media write-back and session capture |
| `DiskFile` (3) | 16 MiB − 1 (`0xFFFFFF`, ProDOS's file limit) | `/uploads/disk-file/<name>`, a host file to import into a disk image (Disk Commander ▸ import) |

- `chooseBrowserFile` is nonblocking and returns false while the picker is busy, while
  a previous result is pending, or on a native build. Results are consumed on the UI
  thread by `MainWindow::renderSessionFileDialog`.
- The disk selector accepts `.dsk`, `.do`, `.d13`, `.po`, `.nib`, `.nb2`, `.woz`,
  `.moof`, `.2mg`, `.2img`, `.hdv`, `.image` and disk archives (`.zip`, `.7z`, `.gz`).
  JavaScript checks size/extension before upload, and the size again after
  `arrayBuffer`; the normal classifier and media loaders still validate format, drive
  compatibility and their own size bounds.
- **File > Import disk and boot...** routes through `insertAndBootImage`. An empty
  drive's Insert action saves its target/profile and routes the result through
  `insertDriveRackImage`/`mountEmptyDrive`, without booting. A changed profile is
  rejected; the mount helper rechecks drive availability, type and occupancy.
- A second upload, even with the same name, never overwrites the first virtual file.
  The original local file is not modified.

## Drops on the canvas

`glfwSetDropCallback` is registered in `main.cpp` for native and WebAssembly builds.
With `-sUSE_GLFW=3`, Emscripten's GLFW library installs `drop`/`dragover` handlers on
the canvas, reads dropped files with `FileReader`, writes them to MEMFS under
`/.glfw_dropped_files/`, then calls `glfw_drop_callback`. `MainWindow::onFileDrop`
queues the paths; `processDriveRackFileDrop` mounts a file on the targeted empty drive
without rebooting, or routes a non-drive drop through the classify/mount/boot path.
Occupied or incompatible drive targets are refused rather than redirected.

**Trap**: a drop does not use `BrowserFiles::Disk`, nor its 64 MiB check and unique
`/uploads/disk-N/` directories. GLFW uses filename-based virtual paths, so a repeated
basename can replace an earlier dropped file in MEMFS. The format loaders retain their
own bounds.

## What survives a reload

- `/uploads` and `/.glfw_dropped_files` are MEMFS, outside `/persistent`: ordinary
  media autosave updates the virtual copy but does not persist it to IndexedDB.
  `Save session...` downloads supported media with the machine.
- `BrowserSessionStore`, driven by `MainWindow_SessionFiles`, checkpoints supported
  machines every ten seconds and at page hide when automatic resume is enabled. This
  is distinct from the settings/layout heartbeat ([persistence](wasm-persistence.md)).
- The checkpoint archive records the intended run state. A fallback restores the older
  archive's state and re-publishes its marker before either generation is written
  again. A setup link reads the active index so an explicit retry can keep the
  committed generation until the new checkpoint is published.
- Reconstruction restores the embedded machine/firmware/cards, without installing ROM
  files, and keeps media detached from their original files. Session bounds/device
  restrictions are independent of the disk-upload limit.

See the [session contract](../session-format.md) and the
[browser import instructions](../USER-GUIDE.md#browser-disk-import). Tests:
[WebAssembly build](wasm-build.md#ci-and-deployment).

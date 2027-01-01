# Browser setup links and embed mode

What the page's URL parameters do: one disk per drive, which one boots, the link back to a setup, and `?embed=1`.

Files: `wasm/setup_link.js`, `wasm/shell.html`, `src/main.cpp`, `src/MainWindow_DriveRack.cpp`, `tools/wasm_links_smoke.mjs`

## One parameter per drive (`--mount`, WASM-004)

- `?sNdM=` (Apple2TS's keys, slot 1-7, drive 1-14), a URL or a bundled path.
  `?boot=sNdM` picks the boot disk, else drive 1 of the highest slot (the Autostart
  scan). Only a drive-1 key can boot: the positional lands in drive 1.
  `?url=`/`?disk=` take the boot when no drive-1 key does; `?nodisk=` keeps its
  meaning.
- A value that is neither an http(s) URL nor a bundle path is refused.
- The planner is a `--pre-js`, so shell.html plans and downloads in a `preRun` (one
  folder per drive under `/uploads/url/`). The boot disk becomes the positional and
  every other drive `--mount sNdM:<path>`, which `main.cpp` applies after the boot and
  the blank disk through `MainWindow::mountIntoDrive`:
  - an empty drive takes the drive rack's `mountEmptyDrive`;
  - one the startup restore already filled takes the storage layer's replacing mount
    (`mountDiskII` / `mountMediaBay`, which flushes a dirty occupant): refusing it
    would make a link silently lose that drive.
- Both use a **read-only scratch `Settings`**, so the mount itself writes nothing;
  like every mounted disk (the positional included), the drive is still remembered at
  quit by `persistRebuildSettings`.
- A page with drive keys or `?embed=1` skips the automatic browser resume
  (`skipBrowserResume`).

**File ▸ Copy link to this setup** hands the profile key and every mounted drive to
`Module.pom2CopySetupLink`, which maps MEMFS paths back (`pom2UrlByPath` for
downloads, the bundle path for bundled disks), writes the clipboard and
`history.replaceState`, and counts what an imported disk kept out. A disk in a //c+'s
own 3.5" drives, which no slot holds, is added to that count
(`pom2::disksOutsideSlots`, pinned `drive_rack_mount`).

Pure parts pinned under node by `wasm_setup_link`.

## Embed mode (`?embed=1`, WASM-005)

`?embed=1` adds `--kiosk`. Under Emscripten `main.cpp` skips the kiosk's monitor
branch (a fullscreen request needs a user gesture), so kiosk is the chrome-free render
in the page canvas, settings read-only.

shell.html posts `{source: 'pom2', event, detail}` to `window.parent` with target
`'*'` (no visitor data in them):

| Event | From |
|---|---|
| `boot` | `pom2FirstFrameReady` (`{preset}`) |
| `pause` / `running` | a 250 ms poll of `pom2_browser_running` |
| `error` | every error path: abort, unhandled rejection, lost WebGL, a drive that could not load |

Nothing is posted without `embed=1` or when the page is the top window.
`tools/wasm_links_smoke.mjs` checks `boot` and the silence of a plain frame;
`pause`/`running` are not tested.
